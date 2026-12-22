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
#include "ota.h"
#include "panel.h"
#include "photos.h"
#include "schedule.h"
#include "screen.h"
#include "settings.h"
#include "version.h"
#include "webui.h"

static constexpr uint32_t SETUP_TIMEOUT_MS = 10 * 60 * 1000UL;   // wifipunt na een knop/fout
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
RTC_DATA_ATTR static long lastCleanDay = -1;          // dag van de laatste witte verversing
RTC_DATA_ATTR static long lastOtaDay = -1;            // dag waarop voor het laatst updates gezocht zijn
static bool otaCheckedThisBoot = false;
static photos::Meta currentMeta;        // gegevens van de foto op het scherm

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

// Ruwe schatting voor een Li-ion-cel (rust, kamertemperatuur); -1 zonder meting.
static int batteryPercent(float v) {
  if (v <= 0.5f) return -1;
  static const float volts[] = {3.30f, 3.50f, 3.60f, 3.70f, 3.80f, 3.90f, 4.00f, 4.10f, 4.20f};
  static const int pct[] = {0, 5, 15, 30, 50, 65, 80, 90, 100};
  if (v <= volts[0]) return 0;
  for (int i = 1; i < 9; i++)
    if (v < volts[i]) return pct[i - 1] + (int)((v - volts[i - 1]) / (volts[i] - volts[i - 1]) * (pct[i] - pct[i - 1]));
  return 100;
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
  schedule::begin(settings);   // klok gelijkzetten (NTP) in de ingestelde tijdzone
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

// Onderschrift en accumelding over de foto heen (in `t`/`f`: het paneel of een voorbeeld).
static void decorate(const Settings &s, const img::Target &t, uint8_t *f) {
  webui::lock();
  const int pct = status.batteryPercent;
  webui::unlock();
  const bool lowBat = HAS_BATTERY && s.lowBatWarn && pct >= 0 && pct <= 10;
  screen::drawOverlay(t, f, photos::captionText(currentMeta, s.caption), lowBat ? "Accu bijna leeg" : "");
}

// Eens per dag (als dat aan staat) eerst wit verversen, tegen spookbeelden.
static void cleanIfDue() {
  const long day = schedule::dayNumber();
  if (!settings.cleanDaily || day < 0 || day == lastCleanDay) return;
  lastCleanDay = day;
  setActivity("scherm schoonmaken (wit)");
  logf("scherm eerst wit verversen\n");
  panel::clear();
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
  status.batteryPercent = batteryPercent(volts);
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
    return schedule::secondsUntilRetry(settings);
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
  status.warning = r.warning;
  if (r.ok) {
    status.photoId = r.meta.id;
    status.photoName = r.meta.name;
    status.photoDate = r.meta.date;
  }
  webui::unlock();
  if (r.warning.length()) logf("let op: %s\n", r.warning.c_str());
  if (r.ok) {
    currentMeta = r.meta;
    decorate(settings, target, frame);
    cleanIfDue();
    photoShown = showFrame();
  } else if (!photoShown) {
    // Er staat nog geen foto: laat zien wat er mis is en waar je het oplost.
    screen::drawMessage(target, frame, "Geen foto opgehaald", r.message,
                        settings.lowPower ? "" : lanUrl());
    showFrame();
  }
  return r.ok ? schedule::secondsUntilNext(settings) : schedule::secondsUntilRetry(settings);
}

// Volgende automatische beurt over `seconds` (en laten zien op de pagina).
static void planNext(uint32_t seconds) {
  nextFetch = millis() + seconds * 1000UL;
  webui::lock();
  status.nextAt = schedule::timeValid() ? time(nullptr) + seconds : 0;
  status.held = settings.hold;
  webui::unlock();
  logf("volgende foto %s\n", settings.hold ? "pas na loslaten (vastgehouden)"
                                           : ("over " + String(seconds / 60) + " min").c_str());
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

// ------------------------------------------------------------ updates

static void setUpdateState(const String &text) {
  webui::lock();
  status.updateState = text;
  webui::unlock();
}

static void installUpdate(const String &url) {
  if (url.isEmpty()) {
    setUpdateState("geen bestand voor dit bordje bij deze release");
    return;
  }
  setActivity("update installeren");
  String err;
  ota::install(url, err, [](int pct) {
    static char b[32];
    snprintf(b, sizeof b, "installeren: %d%%", pct);
    setUpdateState(b);
  });
  setActivity("");
  logf("ERR update: %s\n", err.c_str());
  setUpdateState("mislukt: " + err);
}

static String latestBinUrl;

// Zoekt op GitHub; installeert meteen als dat zo ingesteld is (of `install`).
static void checkUpdates(bool install) {
  if (WiFi.status() != WL_CONNECTED) {
    setUpdateState("geen wifi");
    return;
  }
  setActivity("updates zoeken");
  ota::Release r;
  String err;
  const bool ok = ota::latest(r, err);
  setActivity("");
  otaCheckedThisBoot = true;
  lastOtaDay = schedule::dayNumber();
  webui::lock();
  if (ok) {
    status.updateLatest = r.version;
    status.updatePage = r.page;
    status.updateAvailable = ota::newer(r.version, FW_VERSION) && r.binUrl.length();
    status.updateState = status.updateAvailable ? "nieuwe versie beschikbaar" : "dit is de nieuwste versie";
  } else {
    status.updateState = err;
  }
  const bool available = status.updateAvailable;
  webui::unlock();
  latestBinUrl = ok ? r.binUrl : "";
  logf("updates: %s\n", ok ? (r.version + (available ? " (nieuwer)" : " (niet nieuwer)")).c_str() : err.c_str());
  if (available && (install || settings.otaMode == 2)) installUpdate(latestBinUrl);
}

static void checkUpdatesIfDue() {
  if (settings.otaMode == 0 || setupMode || WiFi.status() != WL_CONNECTED) return;
  const long day = schedule::dayNumber();
  if (day >= 0 ? day != lastOtaDay : !otaCheckedThisBoot) checkUpdates(false);
}

// ------------------------------------------------------------ opdrachten

static void handleActions() {
  const uint8_t a = webui::takeActions();
  if (a & webui::NEVER_SHOW) {
    webui::lock();
    const String id = status.photoId;
    webui::unlock();
    String msg;
    if (photos::neverShow(settings, id, msg)) fetchNow = true;
    logf("nooit meer tonen: %s\n", msg.c_str());
    webui::lock();
    status.lastResult = msg;
    webui::unlock();
  }
  if (a & webui::OTA_CHECK) checkUpdates(false);
  if (a & webui::OTA_INSTALL) {
    if (latestBinUrl.isEmpty()) checkUpdates(true);
    else installUpdate(latestBinUrl);
  }
}

// Voorbeeld voor de webpagina: de huidige foto met andere instellingen, als 4-bit BMP in
// kijkrichting (het grote paneel op halve grootte, dat scheelt geheugen en tijd).
static void makePreview(const Settings &ps) {
  size_t len;
  const uint8_t *jpeg = webui::photoData(len);
  if (!jpeg) {
    webui::publishPreview(nullptr, 0, "er staat geen foto op het scherm");
    return;
  }
  int vw, vh;
  img::viewSize(img::Target{PANEL_W, PANEL_H, ps.rotation, PALETTE, PALETTE_N}, vw, vh);
  const int div = min(vw, vh) >= 900 ? 2 : 1;
  const int pw = vw / div & ~1, ph = vh / div;
  const img::Target pt{pw, ph, 0, PALETTE, PALETTE_N};
  const size_t stride = pw / 2, rowBytes = (stride + 3) & ~(size_t)3;
  const size_t header = 14 + 40 + 16 * 4, total = header + rowBytes * ph;
  uint8_t *bmp = (uint8_t *)heap_caps_calloc(1, total, MALLOC_CAP_SPIRAM);
  uint8_t *pf = (uint8_t *)heap_caps_malloc(stride * ph, MALLOC_CAP_SPIRAM);
  String err;
  if (!bmp || !pf) {
    err = "geen geheugen voor het voorbeeld";
  } else if (photos::renderJpeg(ps, jpeg, len, &currentMeta, pf, err, &pt)) {
    decorate(ps, pt, pf);
    auto le = [&](size_t at, uint32_t v, int n) {
      for (int i = 0; i < n; i++) bmp[at + i] = v >> (8 * i);
    };
    bmp[0] = 'B', bmp[1] = 'M';
    le(2, total, 4);
    le(10, header, 4);
    le(14, 40, 4);
    le(18, pw, 4);
    le(22, ph, 4);   // positief: onderste rij eerst
    le(26, 1, 2);
    le(28, 4, 2);    // 4 bit per pixel, palet van 16
    le(34, rowBytes * ph, 4);
    le(46, 16, 4);
    for (int i = 0; i < PALETTE_N; i++) {   // index in de BMP = paneelcode
      uint8_t *e = bmp + 54 + 4 * PALETTE[i].code;
      e[0] = PALETTE[i].b, e[1] = PALETTE[i].g, e[2] = PALETTE[i].r;
    }
    for (int y = 0; y < ph; y++) memcpy(bmp + header + (size_t)(ph - 1 - y) * rowBytes, pf + (size_t)y * stride, stride);
    free(pf);
    logf("voorbeeld %dx%d klaar\n", pw, ph);
    webui::publishPreview(bmp, total, "");
    return;
  }
  free(pf);
  free(bmp);
  webui::publishPreview(nullptr, 0, err);
}

// ------------------------------------------------------------ setup/loop

void setup() {
  Serial.setRxBufferSize(16384);   // testbeelden komen in grote brokken binnen
  Serial.begin(115200);
  logBegin();
  Serial.setTimeout(500);
  delay(300);
  logf("\nfotolijst %s (%s): %s, PSRAM %lu KB vrij\n", FW_VERSION, FW_ENV, BOARD_NAME,(unsigned long)(ESP.getFreePsram() >> 10));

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
    if (WiFi.status() == WL_CONNECTED) schedule::begin(settings);   // tijdzone kan veranderd zijn
    logf("instellingen opnieuw ingelezen\n");
    planNext(schedule::secondsUntilNext(settings));   // rooster of vasthouden kan veranderd zijn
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
    if (jpeg && photos::renderJpeg(settings, jpeg, len, &currentMeta, frame, err)) {
      decorate(settings, target, frame);
      showFrame();
    } else {
      setActivity("");
      fetchNow = true;   // geen foto meer in het geheugen: dan maar een nieuwe
    }
  }

  handleActions();
  if (Settings ps; webui::takePreviewRequest(ps)) makePreview(ps);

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

  const bool due = !settings.hold && (int32_t)(millis() - nextFetch) >= 0;
  if (fetchNow || due) {
    fetchNow = false;
    if (setupMode) leaveSetup();
    fetchNow = false;
    const bool previous = previousNow;
    previousNow = false;
    planNext(update(previous));
    checkUpdatesIfDue();
    // Zuinig: nog even wakker blijven zodat MQTT de status en foto kan versturen en
    // opdrachten kan ophalen die klaarlagen; daarna slapen tot de volgende foto.
    if (settings.lowPower && !setupMode) sleepAfter = millis() | 1;
  }
  if (sleepAfter && !setupMode && !fetchNow && !rerenderPending) {
    const uint32_t awake = millis() - sleepAfter;
    if ((ha::settled() && awake > 500) || awake > 20000) {
      sleepAfter = 0;
      const int32_t left = (int32_t)(nextFetch - millis());
      // Vastgehouden: alleen de knoppen wekken nog (plus eens per dag, voor updates e.d.).
      sleepUntilNext(settings.hold ? 86400 : left > 1000 ? left / 1000 : 1);
    }
  }
  delay(5);
}
