// Fotolijst-firmware: foto's uit een Immich-album op een kleuren-e-paper.
//
// - Nog niet ingesteld, wifi onbereikbaar of een knop ingedrukt: de lijst opent een eigen
//   wifipunt en toont op het scherm hoe je verbinding maakt met de instellingenpagina.
// - Ingesteld: haalt periodiek een foto op en zet die zelf om voor het paneel.
// - "Altijd aan": blijft wakker; de webinterface is bereikbaar op het thuisnetwerk
//   (http://fotolijst.local of het IP-adres). "Zuinig": diepe slaap tussen foto's; een knop
//   wekt de lijst en opent de instellingen.
// - Serieel (USB, 115200 baud): "NOW" haalt meteen een foto op. Testbeeld: "IMG0", de lijst
//   antwoordt "READY", dan het ruwe frame in blokken van 8 KB die elk met "K" bevestigd
//   worden (tools/convert.py, tools/calibrate.py).
#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>

#include "board.h"
#include "ha.h"
#include "log.h"
#include "panel.h"
#include "photos.h"
#include "screen.h"
#include "settings.h"
#include "webui.h"

static constexpr uint32_t SETUP_TIMEOUT_MS = 10 * 60 * 1000UL;   // wifipunt na een knop/fout
static constexpr uint32_t RETRY_SECONDS = 300;                    // na een mislukte ophaalbeurt
static constexpr uint32_t WIFI_TIMEOUT_MS = 30000;

static Settings settings;
static webui::Status status;
static uint8_t *frame = nullptr;
static img::Target target;

static uint32_t nextFetch = 0;          // millis() van de volgende ophaalbeurt
static uint32_t lastRefresh = 0;        // millis() van de laatste schermverversing (0 = nog niet)
static bool rerenderPending = false;
static uint32_t sleepAfter = 0;         // zuinig: millis() vanaf wanneer de lijst mag slapen (0 = niet)    // huidige foto opnieuw omzetten (nieuwe beeldinstellingen)
static constexpr uint32_t MIN_REFRESH_MS = 180000;   // advies paneelfabrikant: max. 1x per 3 min
static bool fetchNow = false;
static bool previousNow = false;        // bij de volgende beurt de vorige foto i.p.v. een nieuwe
static bool setupMode = false;
static uint32_t setupUntil = 0;         // 0 = blijft open tot de instellingen compleet zijn
RTC_DATA_ATTR static bool photoShown = false;         // staat er een foto (en geen tekstscherm)?
RTC_DATA_ATTR static bool wifiProblemShown = false;   // instructies na een wifistoring al getoond?

// ------------------------------------------------------------ hulpjes

static String lanUrl() {
  if (WiFi.status() != WL_CONNECTED) return "";
  return "http://" + WiFi.localIP().toString();
}

static float batteryVolts() {
  if (PIN_BAT_ADC < 0) return 0;
  digitalWrite(PIN_BAT_ADC_EN, HIGH);
  delay(5);
  uint32_t mv = 0;
  for (int i = 0; i < 8; i++) mv += analogReadMilliVolts(PIN_BAT_ADC);
  digitalWrite(PIN_BAT_ADC_EN, LOW);
  return mv / 8 * 2 / 1000.0f;   // deler 1:2 (schatting)
}

// Ingedrukte knop (GPIO) of -1. Wacht tot hij weer losgelaten is (max. 2 s), tegen dender.
static int pressedButton() {
  for (int pin : BUTTON_PINS) {
    if (pin < 0 || digitalRead(pin) != LOW) continue;
    delay(30);
    if (digitalRead(pin) != LOW) continue;
    uint32_t t = millis();
    while (digitalRead(pin) == LOW && millis() - t < 2000) delay(10);
    return pin;
  }
  return -1;
}

static const char *buttonName(int pin) {
  if (pin < 0) return "?";   // bord zonder knoppen: BUTTON_* zijn dan ook -1
  return pin == BUTTON_NEW ? "nieuwe foto" : pin == BUTTON_PREV ? "vorige foto" : pin == BUTTON_SETUP ? "instellen" : "?";
}

static bool connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  if (settings.wifiSsid.isEmpty()) return false;
  logf("WiFi verbinden met '%s'...\n", settings.wifiSsid.c_str());
  WiFi.mode(webui::accessPointActive() ? WIFI_AP_STA : WIFI_STA);
  WiFi.setHostname(settings.hostname.c_str());
  WiFi.begin(settings.wifiSsid.c_str(), settings.wifiPass.c_str());
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - t > WIFI_TIMEOUT_MS) {
      logf("ERR WiFi: geen verbinding (status %d)\n", WiFi.status());
      return false;
    }
    delay(100);
  }
  logf("WiFi ok, ip %s\n", WiFi.localIP().toString().c_str());
  if (!settings.lowPower && MDNS.begin(settings.hostname.c_str())) MDNS.addService("http", "tcp", 80);
  return true;
}

static void setActivity(const char *what) {
  webui::lock();
  status.activity = what;
  webui::unlock();
}

// Scherm verversen en de pagina laten weten wat er nu op staat.
static bool showFrame() {
  setActivity("scherm verversen");
  bool ok = panel::show(frame);
  lastRefresh = millis() | 1;
  setActivity("");
  return ok;
}

// ------------------------------------------------------------ toestanden

static void enterSetup(const String &reason, uint32_t timeoutMs) {
  logf("instellen: %s\n", reason.c_str());
  webui::startAccessPoint();
  setupMode = true;
  setupUntil = timeoutMs ? millis() + timeoutMs : 0;
  screen::SetupInfo info{reason, apName(), settings.apPassword, lanUrl()};
  screen::drawSetup(target, frame, info);
  webui::dropPhoto();
  webui::lock();
  status.photoId = "";
  webui::unlock();
  showFrame();
  photoShown = false;
}

static void leaveSetup() {
  setupMode = false;
  webui::stopAccessPoint();
  fetchNow = true;
}

static void sleepUntilNext(uint32_t seconds) {
  logf("slapen voor %lu s\n", (unsigned long)seconds);
  Serial.flush();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  uint64_t mask = 0;
  for (int pin : BUTTON_PINS)
    if (pin >= 0) mask |= 1ULL << pin;
  if (mask) esp_sleep_enable_ext1_wakeup_io(mask, ESP_EXT1_WAKEUP_ANY_LOW);
  esp_deep_sleep_start();
}

// Eén ophaalbeurt; geeft het aantal seconden tot de volgende terug.
static uint32_t update(bool previous = false) {
  const float volts = batteryVolts();
  webui::lock();
  status.batteryVolts = volts;
  webui::unlock();
  setActivity("verbinden met wifi");
  if (!connectWifi()) {
    setActivity("");
    // Eén keer de instructies (en 10 minuten het wifipunt); daarna stil opnieuw proberen, zodat
    // de lijst bij een langere storing niet steeds ververst en in de zuinige stand blijft slapen.
    // Met de instellen-knop komt het wifipunt altijd terug.
    if (!wifiProblemShown) {
      wifiProblemShown = true;
      enterSetup("Kan geen verbinding maken met wifi-netwerk '" + settings.wifiSsid + "'.", SETUP_TIMEOUT_MS);
    }
    return RETRY_SECONDS;
  }
  wifiProblemShown = false;
  uint32_t t = millis();
  webui::dropPhoto();   // geheugen vrijmaken voor de nieuwe download
  photos::Result r = previous ? photos::fetchPrevious(settings, frame, setActivity)
                              : photos::fetchFrame(settings, frame, setActivity);
  webui::publishPhoto(r.jpeg, r.jpegLen);
  logf("%s: %s (%lu ms)\n", r.ok ? "opgehaald" : "ERR", r.message.c_str(), (unsigned long)(millis() - t));
  webui::lock();
  status.lastResult = r.message;
  status.lastOk = r.ok;
  status.lastMillis = millis();
  status.activity = "";
  if (r.ok) {
    status.photoId = r.id;
    status.photoName = r.name;
    status.photoDate = r.date;
  }
  webui::unlock();
  if (r.ok) {
    photoShown = showFrame();
  } else if (!photoShown) {
    // Er staat nog geen foto: laat zien wat er mis is en waar je het oplost.
    screen::drawMessage(target, frame, "Geen foto opgehaald", r.message,
                        settings.lowPower ? "" : lanUrl());
    showFrame();
  }
  return r.ok ? r.sleepSeconds : RETRY_SECONDS;
}

// ------------------------------------------------------------ serieel testbeeld

static void handleSerial() {
  Stream *port = commandPort();
  if (!port) return;
  Stream &in = *port;
  char head[5] = {0};
  if (in.readBytes(head, 3) != 3) return;
  if (!strncmp(head, "PAG", 3)) {   // voorbeeldpagina met verzonnen gegevens, voor de README
    const String page = webui::demoPage();
    Serial.print("<<<PAGE\n");
    Serial.print(page);
    Serial.print("\nPAGE>>>\n");
    return;
  }
  if (!strncmp(head, "NOW", 3)) {
    fetchNow = true;
    return;
  }
  if (strncmp(head, "IMG", 3) || in.readBytes(head + 3, 1) != 1 || head[3] != '0') return;
  // Handdruk: de pc stuurt het beeld pas als de lijst echt leest (ze kan net bezig zijn
  // geweest met een foto; wat dan binnenkomt, raakt deels verloren).
  // Daarna in blokken van 8 KB, elk bevestigd met "K": de native USB houdt de pc niet
  // tegen als de ontvangstbuffer vol is, dus de pc wacht op die bevestiging.
  constexpr size_t CHUNK = 8192;
  logf("READY\n");
  size_t got = 0, acked = 0;
  uint32_t last = millis();
  while (got < FRAME_BYTES) {
    int n = in.available();
    if (n > 0) {
      got += commandRead(port, frame + got, min((size_t)n, (size_t)(FRAME_BYTES - got)));
      last = millis();
      if (got - acked >= CHUNK && got < FRAME_BYTES) {
        acked += CHUNK;
        port->print("K\n");
      }
    } else if (millis() - last > 5000) {
      logf("ERR timeout na %u bytes\n", (unsigned)got);
      return;
    }
  }
  logf("OK ontvangen\n");
  webui::dropPhoto();
  webui::lock();
  status.photoId = "";
  webui::unlock();
  bool ok = showFrame();
  logf("%s\n", ok ? "DONE" : "ERR refresh");
  photoShown = ok;
  nextFetch = millis() + 600000UL;   // testbeeld 10 minuten laten staan
}

// ------------------------------------------------------------ setup/loop

void setup() {
  Serial.setRxBufferSize(16384);   // testbeelden komen in grote brokken binnen
  Serial.begin(115200);
  logBegin();
  Serial.setTimeout(500);
  delay(300);
  logf("\nfotolijst: %s, PSRAM %lu KB vrij\n", BOARD_NAME, (unsigned long)(ESP.getFreePsram() >> 10));

  for (int pin : BUTTON_PINS)
    if (pin >= 0) pinMode(pin, INPUT);
  if (PIN_BAT_ADC_EN >= 0) pinMode(PIN_BAT_ADC_EN, OUTPUT);

  settings = loadSettings();
  target = {PANEL_W, PANEL_H, settings.rotation, PALETTE, PALETTE_N};
  frame = (uint8_t *)heap_caps_malloc(FRAME_BYTES, MALLOC_CAP_SPIRAM);
  if (!frame) {
    logf("ERR geen geheugen voor het frame\n");
    return;
  }
  panel::begin();
  webui::begin(&settings, &status);

  int wakeButton = -1;
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) {
    const uint64_t mask = esp_sleep_get_ext1_wakeup_status();
    for (int pin : BUTTON_PINS)
      if (pin >= 0 && (mask >> pin) & 1) wakeButton = pin;
    logf("gewekt door knop GPIO %d (%s)\n", wakeButton, buttonName(wakeButton));
  }
  logf("instellingen: wifi '%s', album '%s', elke %lu s, stand %d, %s, naam '%s', MQTT %s\n",
       settings.wifiSsid.c_str(), settings.immichAlbum.c_str(), (unsigned long)settings.refreshSeconds,
       settings.rotation, settings.lowPower ? "zuinig" : "altijd aan", settings.hostname.c_str(),
       settings.mqttHost.length() ? settings.mqttHost.c_str() : "uit");

  if (!settings.complete()) {
    enterSetup("Nog niet ingesteld.", 0);
  } else if (wakeButton >= 0 && wakeButton == BUTTON_SETUP) {
    connectWifi();   // zodat ook het adres op het thuisnetwerk getoond kan worden
    enterSetup("Instellingen geopend met de knop.", SETUP_TIMEOUT_MS);
  } else {
    previousNow = wakeButton >= 0 && wakeButton == BUTTON_PREV;
    fetchNow = true;
  }
}

void loop() {
  if (!frame) {
    delay(1000);
    return;
  }
  handleSerial();

  if (webui::takeRestartRequest()) {
    delay(1500);   // antwoord nog laten versturen
    ESP.restart();
  }
  if (bool prev; webui::takeFetchRequest(prev)) {
    fetchNow = true;
    previousNow = prev;
  }

  bool rerender;
  if (webui::takeApplyRequest(rerender)) {
    webui::lock();
    settings = loadSettings();
    webui::unlock();
    target.rotation = settings.rotation;
    logf("instellingen opnieuw ingelezen\n");
    const uint32_t soonest = millis() + settings.refreshSeconds * 1000UL;
    if ((int32_t)(nextFetch - soonest) > 0) nextFetch = soonest;   // korter interval: meteen gelden
    if (rerender && photoShown) {
      rerenderPending = true;
      if (lastRefresh && millis() - lastRefresh < MIN_REFRESH_MS) setActivity("wachten tot het scherm weer mag verversen");
    }
  }
  if (rerenderPending && !setupMode && (!lastRefresh || millis() - lastRefresh >= MIN_REFRESH_MS)) {
    rerenderPending = false;
    size_t len;
    const uint8_t *jpeg = webui::photoData(len);
    String err;
    setActivity("foto opnieuw omzetten");
    if (jpeg && photos::renderJpeg(settings, jpeg, len, frame, err)) {
      showFrame();
    } else {
      setActivity("");
      fetchNow = true;   // geen foto meer in het geheugen: dan maar een nieuwe
    }
  }

  if (setupMode) {
    if (setupUntil && (int32_t)(millis() - setupUntil) >= 0 && settings.complete()) leaveSetup();
    if (!fetchNow) {
      delay(5);
      return;
    }
  } else if (int pin = pressedButton(); pin >= 0) {
    logf("knop GPIO %d (%s)\n", pin, buttonName(pin));
    if (pin == BUTTON_SETUP) {
      enterSetup("Instellingen geopend met de knop.", SETUP_TIMEOUT_MS);
      return;
    }
    fetchNow = true;
    previousNow = pin == BUTTON_PREV;
  }

  if (fetchNow || (int32_t)(millis() - nextFetch) >= 0) {
    fetchNow = false;
    if (setupMode) leaveSetup();
    fetchNow = false;
    const bool previous = previousNow;
    previousNow = false;
    uint32_t wait = update(previous);
    nextFetch = millis() + wait * 1000UL;
    // Zuinig: nog even wakker blijven zodat MQTT de status en foto kan versturen en
    // opdrachten kan ophalen die klaarlagen; daarna slapen tot de volgende foto.
    if (settings.lowPower && !setupMode) sleepAfter = millis() | 1;
  }
  if (sleepAfter && !setupMode && !fetchNow && !rerenderPending) {
    const uint32_t awake = millis() - sleepAfter;
    if ((ha::settled() && awake > 500) || awake > 20000) {
      sleepAfter = 0;
      const int32_t left = (int32_t)(nextFetch - millis());
      sleepUntilNext(left > 1000 ? left / 1000 : 1);
    }
  }
  delay(5);
}
