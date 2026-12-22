// Fotolijst-firmware: foto's uit een Immich-album op een kleuren-e-paper.
//
// - Nog niet ingesteld, wifi onbereikbaar of een knop ingedrukt: de lijst opent een eigen
//   wifipunt en toont op het scherm hoe je verbinding maakt met de instellingenpagina.
// - Ingesteld: haalt periodiek een foto op en zet die zelf om voor het paneel.
// - "Altijd aan": blijft wakker; de webinterface is bereikbaar op het thuisnetwerk
//   (http://fotolijst.local of het IP-adres). "Zuinig": diepe slaap tussen foto's; een knop
//   wekt de lijst en opent de instellingen.
// - Serieel (USB, 115200 baud): "NOW" haalt meteen een foto op; "IMG0" + frame toont een
//   testbeeld (tools/convert.py, tools/calibrate.py).
#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>

#include "board.h"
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
static bool fetchNow = false;
static bool setupMode = false;
static uint32_t setupUntil = 0;         // 0 = blijft open tot de instellingen compleet zijn
RTC_DATA_ATTR static bool photoShown = false;   // staat er een foto (en geen tekstscherm)?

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

static bool buttonPressed() {
  for (int pin : BUTTON_PINS)
    if (pin >= 0 && digitalRead(pin) == LOW) return true;
  return false;
}

static bool connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  if (settings.wifiSsid.isEmpty()) return false;
  logf("WiFi verbinden met '%s'...\n", settings.wifiSsid.c_str());
  WiFi.mode(webui::accessPointActive() ? WIFI_AP_STA : WIFI_STA);
  WiFi.setHostname("fotolijst");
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
  if (!settings.lowPower) MDNS.begin("fotolijst");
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
static uint32_t update() {
  const float volts = batteryVolts();
  webui::lock();
  status.batteryVolts = volts;
  webui::unlock();
  setActivity("verbinden met wifi");
  if (!connectWifi()) {
    setActivity("");
    enterSetup("Kan geen verbinding maken met wifi-netwerk '" + settings.wifiSsid + "'.",
               SETUP_TIMEOUT_MS);
    return RETRY_SECONDS;
  }
  uint32_t t = millis();
  webui::dropPhoto();   // geheugen vrijmaken voor de nieuwe download
  photos::Result r = photos::fetchFrame(settings, frame, setActivity);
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
  if (!Serial.available()) return;
  char head[5] = {0};
  if (Serial.readBytes(head, 3) != 3) return;
  if (!strncmp(head, "NOW", 3)) {
    fetchNow = true;
    return;
  }
  if (strncmp(head, "IMG", 3) || Serial.readBytes(head + 3, 1) != 1 || head[3] != '0') return;
  size_t got = 0;
  uint32_t last = millis();
  while (got < FRAME_BYTES) {
    int n = Serial.available();
    if (n > 0) {
      got += Serial.readBytes(frame + got, min((size_t)n, (size_t)(FRAME_BYTES - got)));
      last = millis();
    } else if (millis() - last > 3000) {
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
  Serial.begin(115200);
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

  const bool buttonWake = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1;
  logf("instellingen: wifi '%s', album '%s', elke %lu s, stand %d, %s\n", settings.wifiSsid.c_str(),
       settings.immichAlbum.c_str(), (unsigned long)settings.refreshSeconds, settings.rotation,
       settings.lowPower ? "zuinig" : "altijd aan");

  if (!settings.complete()) {
    enterSetup("Nog niet ingesteld.", 0);
  } else if (buttonWake) {
    connectWifi();   // zodat ook het adres op het thuisnetwerk getoond kan worden
    enterSetup("Instellingen geopend met de knop.", SETUP_TIMEOUT_MS);
  } else {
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
  if (webui::takeFetchRequest()) fetchNow = true;

  if (setupMode) {
    if (setupUntil && (int32_t)(millis() - setupUntil) >= 0 && settings.complete()) leaveSetup();
    if (!fetchNow) {
      delay(5);
      return;
    }
  } else if (buttonPressed()) {
    enterSetup("Instellingen geopend met de knop.", SETUP_TIMEOUT_MS);
    return;
  }

  if (fetchNow || (int32_t)(millis() - nextFetch) >= 0) {
    fetchNow = false;
    if (setupMode) leaveSetup();
    fetchNow = false;
    uint32_t wait = update();
    if (settings.lowPower && !setupMode) sleepUntilNext(wait);
    nextFetch = millis() + wait * 1000UL;
  }
  delay(5);
}
