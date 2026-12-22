#include "webui.h"

#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>

#include "board.h"
#include "ha.h"
#include "log.h"

namespace webui {

static WebServer server(80);
static DNSServer dns;
static Settings *cfg = nullptr;
static Status *status = nullptr;
static volatile bool apOn = false;
static volatile bool prevReq = false;
static volatile bool restartReq = false, fetchReq = false, applyReq = false, rerenderReq = false;
static SemaphoreHandle_t mutex = nullptr;   // server, DNS, status en shown[]
static uint8_t *photo = nullptr;            // JPEG van de foto op het scherm
static size_t photoLen = 0;
static uint32_t photoVersion = 0;
static String scanOptions;   // <option>-lijst met gevonden netwerken

static String esc(const String &s) {
  String o;
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      default: o += c;
    }
  }
  return o;
}

static void scanNetworks() {
  int n = WiFi.scanNetworks();
  scanOptions = "";
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i);
    if (s.length() && scanOptions.indexOf("\"" + esc(s) + "\"") < 0)
      scanOptions += "<option value=\"" + esc(s) + "\">";
  }
  WiFi.scanDelete();
}

static String option(const String &value, const String &label, bool selected) {
  return "<option value=\"" + value + "\"" + (selected ? " selected" : "") + ">" + label + "</option>";
}

static const char *CSS =
    "body{font-family:system-ui,sans-serif;max-width:40em;margin:1em auto;padding:0 1em;color:#222}"
    "h1{font-size:1.5em}fieldset{border:1px solid #ccc;border-radius:8px;margin:1em 0;padding:.5em 1em}"
    "legend{font-weight:bold}label{display:block;margin:.6em 0 .2em}"
    "input,select{width:100%;padding:.5em;font-size:1em;box-sizing:border-box}"
    "input[type=checkbox]{width:auto}button{font-size:1.1em;padding:.6em 1.2em;margin:.5em .5em .5em 0}"
    ".hint{color:#666;font-size:.9em}.ok{color:#2e7d32}.err{color:#c0392b}"
    "table{border-collapse:collapse}td{padding:.2em .8em .2em 0}"
    "img{max-width:100%;max-height:70vh;border:1px solid #ccc}.pw{display:flex}.pw button{margin:0 0 0 .3em;padding:0 .6em;font-size:1.2em}";

// Wachtwoordveld met een oogje om te zien wat je getypt hebt.
static String secretField(const char *name, const String &value) {
  return String("<div class=pw><input name=") + name + " id=" + name +
         " type=password autocomplete=off value=\"" + esc(value) +
         "\"><button type=button aria-label=\"Laat zien\" onclick=\"var i=document.getElementById('" + name +
         "');i.type=i.type=='password'?'text':'password'\">&#128065;</button></div>";
}

// Wachtwoord voor de pagina, als dat is ingesteld. Via het eigen wifipunt nooit: dat is al
// beveiligd met het wachtwoord op het scherm, en zo kom je er altijd weer in.
static bool allowed() {
  if (cfg->webPass.isEmpty()) return true;
  if (apOn && server.client().localIP() == WiFi.softAPIP()) return true;
  if (server.authenticate("fotolijst", cfg->webPass.c_str())) return true;
  logf("web: wachtwoord gevraagd\n");
  server.requestAuthentication(BASIC_AUTH, "Fotolijst", "Wachtwoord nodig");
  return false;
}

// Wat de pagina over het netwerk laat zien (los gehouden, zodat er ook een voorbeeldpagina
// met verzonnen gegevens van te maken is, zie demoPage).
struct PageNet {
  bool connected = false, ap = false;
  String ssid, ip, mac, apName, apIp, scanOptions, mqttStatus;
  int rssi = 0;
  bool photo = false;
  uint32_t photoVersion = 0, minutesAgo = 0;
};

static String renderPage(const Settings &s, const Status &st, const PageNet &n) {
  String h;
  h.reserve(8000);
  h += "<!DOCTYPE html><html lang=nl><head><meta charset=utf-8>"
       "<meta name=viewport content='width=device-width,initial-scale=1'><title>Fotolijst</title>";
  if (st.activity.length()) h += "<meta http-equiv=refresh content=10>";   // klaar? dan nieuwe foto
  h += "<style>";
  h += CSS;
  h += "</style></head><body><h1>Fotolijst</h1>";

  // Status
  h += "<fieldset><legend>Status</legend><table>";
  h += "<tr><td>Lijst</td><td>" + esc(BOARD_NAME) + "</td></tr>";
  if (n.connected) {
    const String &ip = n.ip;
    h += "<tr><td>Wifi</td><td>" + esc(n.ssid) + " (" + String(n.rssi) + " dBm)</td></tr>";
    h += "<tr><td>Adres</td><td><a href=\"http://" + ip + "/\">" + ip + "</a>";
    if (!s.lowPower)
      h += " &middot; <a href=\"http://" + esc(s.hostname) + ".local/\">" + esc(s.hostname) + ".local</a>";
    h += "</td></tr>";
  } else {
    h += "<tr><td>Wifi</td><td>niet verbonden</td></tr>";
  }
  if (n.ap)
    h += "<tr><td>Wifipunt</td><td>" + esc(n.apName) + " (" + n.apIp + ")</td></tr>";
  h += "<tr><td>MAC</td><td>" + n.mac + "</td></tr>";
  String ago = st.lastMillis ? " (" + String(n.minutesAgo) + " min geleden)" : "";
  h += "<tr><td>Laatste foto</td><td class=" + String(st.lastOk ? "ok" : "err") + ">" +
       esc(st.lastResult) + ago + "</td></tr>";
  if (st.batteryVolts > 0)
    h += "<tr><td>Accu</td><td>ca. " + String(st.batteryVolts, 2) + " V</td></tr>";
  if (st.activity.length())
    h += "<tr><td>Nu bezig</td><td>" + esc(st.activity) + "&hellip;</td></tr>";
  h += "</table>";
  if (n.photo) {
    h += "<p><a href=/photo.jpg><img src=\"/photo.jpg?v=" + String(n.photoVersion) +
         "\" alt=\"de foto op het scherm\"></a></p>";
  }
  if (st.photoId.length()) {
    h += "<p>" + esc(st.photoName);
    if (st.photoDate.length()) h += (st.photoName.length() ? ", " : "") + esc(st.photoDate);
    h += " &middot; <a target=_blank href=\"" + esc(s.immichUrl) + "/photos/" + esc(st.photoId) +
         "\">in Immich openen</a></p>";
  }
  h += "<form method=post action=/now><button>Nu een nieuwe foto</button>"
       "<button formaction=/prev>Vorige foto</button></form></fieldset>";

  h += "<form method=post action=/save>";

  // Wifi
  h += "<fieldset><legend>Wifi</legend><label>Netwerk (alleen 2,4 GHz)</label>"
       "<input name=ssid list=nets required value=\"" + esc(s.wifiSsid) + "\"><datalist id=nets>" +
       n.scanOptions + "</datalist><label>Wachtwoord</label>" + secretField("pass", s.wifiPass) +
       "<label>Naam op het netwerk</label><input name=host required maxlength=32 pattern=\"[a-z0-9]([a-z0-9\\-]*[a-z0-9])?\" value=\"" +
       esc(s.hostname) + "\"><div class=hint>Kleine letters, cijfers en '-'. De lijst is dan ook bereikbaar als "
       "http://<i>naam</i>.local (niet in de zuinige stand).</div></fieldset>";

  // Immich
  h += "<fieldset><legend>Immich</legend><label>Adres</label>"
       "<input name=url type=url required placeholder=\"https://photos.example.net\" value=\"" +
       esc(s.immichUrl) + "\"><label>API-sleutel</label>" + secretField("key", s.immichKey) +
       "<div class=hint>In Immich: Account Settings &rarr; API Keys. Alleen de rechten "
       "album.read, asset.read en asset.view zijn nodig.</div>"
       "<label>Album (naam of id)</label><input name=album required value=\"" + esc(s.immichAlbum) +
       "\"></fieldset>";

  // Lijstje
  h += "<fieldset><legend>Lijstje</legend><label>Stand</label><select name=rot>";
  for (int r : {0, 90, 180, 270}) h += option(String(r), esc(rotationName(r)), s.rotation == r);
  h += "</select><div class=hint>Staat het beeld op zijn kop, kies dan dezelfde stand &ldquo;180&deg; gedraaid&rdquo;.</div>";
  h += "<label>Foto's die niet in die stand passen</label><select name=fit>";
  h += option("crop", "bijsnijden zodat het scherm vol is", !s.contain);
  h += option("contain", "helemaal tonen, met witte randen", s.contain);
  h += "</select><label><input type=checkbox name=match value=1" + String(s.onlyMatching ? " checked" : "") +
       "> Liefst foto's in dezelfde stand als het lijstje</label>";
  h += "<label>Nieuwe foto</label><select name=refresh>";
  const uint32_t *refreshes = REFRESH_OPTIONS;
  const char *const *refreshLabels = REFRESH_LABELS;
  bool found = false;
  for (int i = 0; i < 7; i++) {
    found |= s.refreshSeconds == refreshes[i];
    h += option(String(refreshes[i]), refreshLabels[i], s.refreshSeconds == refreshes[i]);
  }
  if (!found) h += option(String(s.refreshSeconds), "elke " + String(s.refreshSeconds) + " s", true);
  h += "</select>";
  if (HAS_BATTERY) {
    h += "<label>Stroom</label><select name=power>";
    h += option("always", "altijd aan (USB-voeding); instellingen altijd bereikbaar", !s.lowPower);
    h += option("low", "zuinig (accu): slaapt tussen foto's; instellingen via een knop op het bordje",
                s.lowPower);
    h += "</select>";
  }
  h += "</fieldset>";

  // Beeld
  auto num = [&](const char *name, const char *label, float v, const char *hint) {
    h += "<label>" + String(label) + "</label><input name=" + name +
         " type=number step=0.05 min=0 max=3 value=\"" + String(v, 2) + "\"><div class=hint>" + hint + "</div>";
  };
  h += "<fieldset><legend>Home Assistant (MQTT)</legend><label>Broker</label><input name=mqhost "
       "placeholder=\"leeg = uit\" value=\"" + esc(s.mqttHost) + "\"><label>Poort</label><input name=mqport "
       "type=number min=1 max=65535 value=\"" + String(s.mqttPort) + "\"><label>Gebruiker</label><input name=mquser "
       "autocomplete=off value=\"" + esc(s.mqttUser) + "\"><label>Wachtwoord</label>" + secretField("mqpass", s.mqttPass) +
       "<div class=hint>Home Assistant vindt de lijst dan vanzelf (MQTT discovery). Status: " + esc(n.mqttStatus) +
       ".</div></fieldset>";
  h += "<fieldset><legend>Toegang</legend><label>Wachtwoord voor deze pagina</label>" +
       secretField("webpass", s.webPass) +
       "<div class=hint>Leeg = geen wachtwoord. Gebruikersnaam: fotolijst. Via het eigen wifipunt van "
       "de lijst is het nooit nodig.</div></fieldset>";
  h += "<fieldset><legend>Beeld</legend>";
  num("sat", "Verzadiging", s.saturation, "1 = origineel; hoger = kleurrijker");
  num("con", "Contrast", s.contrast, "1 = origineel");
  num("bri", "Helderheid", s.brightness, "1 = origineel");
  num("warm", "Warmte", s.warmth, "0 = neutraal; tot 0,15 trekt naar rood");
  // Terug naar de standaardwaarden: vult alleen de velden in, opslaan doe je zelf.
  const Settings d;
  h += "<button type=button onclick=\"var f=this.form,v={sat:" + String(d.saturation, 2) +
       ",con:" + String(d.contrast, 2) + ",bri:" + String(d.brightness, 2) + ",warm:" + String(d.warmth, 2) +
       "};for(var k in v)f[k].value=v[k].toFixed(2)\">Standaardwaarden</button>"
       "<div class=hint>Vult de standaardwaarden in; druk daarna op Opslaan.</div>";
  h += "</fieldset><button>Opslaan</button></form></body></html>";
  return h;
}

static void handleRoot() {
  logf("web: GET /\n");
  if (!allowed()) return;
  PageNet n;
  n.connected = WiFi.status() == WL_CONNECTED;
  n.ssid = WiFi.SSID();
  n.ip = WiFi.localIP().toString();
  n.rssi = WiFi.RSSI();
  n.mac = WiFi.macAddress();
  n.ap = apOn;
  n.apName = apName();
  n.apIp = WiFi.softAPIP().toString();
  n.scanOptions = scanOptions;
  n.mqttStatus = ha::statusText();
  n.photo = photo != nullptr;
  n.photoVersion = photoVersion;
  n.minutesAgo = status->lastMillis ? (millis() - status->lastMillis) / 60000 : 0;
  server.send(200, "text/html; charset=utf-8", renderPage(*cfg, *status, n));
}

String demoPage() {
  Settings s;   // standaardwaarden, aangevuld met verzonnen gegevens
  s.wifiSsid = "Thuisnetwerk";
  s.wifiPass = "voorbeeld-wachtwoord";
  s.immichUrl = "https://photos.example.net";
  s.immichKey = "voorbeeld-api-sleutel";
  s.immichAlbum = "Fotolijst";
  s.refreshSeconds = 3600;
  s.mqttHost = "homeassistant.local";
  s.mqttUser = "fotolijst";
  s.mqttPass = "voorbeeld";
  Status st;
  st.lastResult = "staande foto 3f2a9c1e";
  st.lastOk = true;
  st.lastMillis = 1;
  st.batteryVolts = HAS_BATTERY ? 4.07f : 0;
  st.photoId = "3f2a9c1e-0000-0000-0000-000000000000";
  st.photoName = "IMG_2041.jpg";
  st.photoDate = "14-07-2025";
  PageNet n;
  n.connected = true;
  n.ssid = s.wifiSsid;
  n.ip = "192.0.2.34";   // documentatie-adres (RFC 5737)
  n.rssi = -58;
  n.mac = "02:00:00:12:34:56";
  n.scanOptions = "<option value=\"Thuisnetwerk\"><option value=\"Buren\">";
  n.mqttStatus = "verbonden met homeassistant.local";
  n.photo = true;
  n.photoVersion = 1;
  n.minutesAgo = 12;
  return renderPage(s, st, n);
}

static void page(const String &title, const String &text) {
  String h = "<!DOCTYPE html><html lang=nl><head><meta charset=utf-8>"
             "<meta name=viewport content='width=device-width,initial-scale=1'><style>";
  h += CSS;
  h += "</style></head><body><h1>" + title + "</h1><p>" + text + "</p><p><a href=/>Terug</a></p></body></html>";
  server.send(200, "text/html; charset=utf-8", h);
}

static void handleSave() {
  logf("web: POST /save\n");
  if (!allowed()) return;
  Settings s = *cfg;
  s.wifiSsid = server.arg("ssid");
  s.wifiSsid.trim();
  s.wifiPass = server.arg("pass");   // leeg = open netwerk
  s.immichUrl = server.arg("url");
  s.immichUrl.trim();
  while (s.immichUrl.endsWith("/")) s.immichUrl.remove(s.immichUrl.length() - 1);
  s.immichKey = server.arg("key");
  s.immichKey.trim();
  s.immichAlbum = server.arg("album");
  s.immichAlbum.trim();
  s.rotation = server.arg("rot").toInt();
  s.contain = server.arg("fit") == "contain";
  s.onlyMatching = server.hasArg("match");
  s.refreshSeconds = max(180L, server.arg("refresh").toInt());
  if (HAS_BATTERY) s.lowPower = server.arg("power") == "low";
  s.saturation = server.arg("sat").toFloat();
  s.contrast = server.arg("con").toFloat();
  s.brightness = server.arg("bri").toFloat();
  s.warmth = constrain(server.arg("warm").toFloat(), 0.0f, 0.3f);
  s.webPass = server.arg("webpass");
  s.mqttHost = server.arg("mqhost");
  s.mqttHost.trim();
  s.mqttPort = constrain(server.arg("mqport").toInt(), 1L, 65535L);
  s.mqttUser = server.arg("mquser");
  s.mqttUser.trim();
  s.mqttPass = server.arg("mqpass");
  s.hostname = server.arg("host");
  s.hostname.trim();
  s.hostname.toLowerCase();

  if (!s.immichUrl.startsWith("http://") && !s.immichUrl.startsWith("https://")) {
    logf("web: niet opgeslagen, adres begint niet met http(s)://\n");
    page("Niet opgeslagen", "Het Immich-adres moet met https:// of http:// beginnen.");
    return;
  }
  if (!validHostname(s.hostname)) {
    page("Niet opgeslagen", "De naam op het netwerk mag alleen kleine letters, cijfers en '-' bevatten "
                            "(hoogstens 32 tekens, niet beginnen of eindigen met '-').");
    return;
  }
  if (s.wifiSsid.isEmpty() || s.immichKey.isEmpty() || s.immichAlbum.isEmpty()) {
    logf("web: niet opgeslagen, verplicht veld leeg (wifi %d, sleutel %d, album %d)\n", s.wifiSsid.isEmpty(),
         s.immichKey.isEmpty(), s.immichAlbum.isEmpty());
    page("Niet opgeslagen", "Vul in elk geval het wifi-netwerk, de API-sleutel en het album in.");
    return;
  }
  const Change change = submitSettings(s, "de webinterface");
  if (change != Change::Restart) {
    page("Opgeslagen",
         change == Change::Rerender ? "De huidige foto wordt opnieuw omgezet met de nieuwe instellingen. Het scherm "
                    "ververst hoogstens eens per 3 minuten (dat spaart het paneel), dus het kan even duren."
                  : "De nieuwe instellingen gelden vanaf nu.");
    return;
  }
  page("Opgeslagen",
       String(status->activity.length() ? "Zodra de lijst klaar is met " + esc(status->activity) + ": " : "") +
       "De fotolijst start opnieuw, maakt verbinding met &ldquo;" + esc(s.wifiSsid) +
           "&rdquo; en haalt een foto op. Dat duurt ongeveer een minuut. Lukt het niet, dan "
           "verschijnen de instructies weer op het scherm.");
}

Change submitSettings(const Settings &s, const char *source) {
  const Settings &o = *cfg;
  const bool restart = !o.complete() || s.wifiSsid != o.wifiSsid || s.wifiPass != o.wifiPass ||
                       s.immichUrl != o.immichUrl || s.immichKey != o.immichKey ||
                       s.immichAlbum != o.immichAlbum || s.lowPower != o.lowPower || s.hostname != o.hostname ||
                       s.mqttHost != o.mqttHost || s.mqttPort != o.mqttPort || s.mqttUser != o.mqttUser ||
                       s.mqttPass != o.mqttPass;
  const bool rerender = s.rotation != o.rotation || s.contain != o.contain || s.saturation != o.saturation ||
                        s.contrast != o.contrast || s.brightness != o.brightness || s.warmth != o.warmth;
  saveSettings(s);   // *cfg niet hier aanpassen: de hoofdtaak leest het opnieuw in
  logf("instellingen opgeslagen via %s (%s)\n", source,
       restart ? "herstart" : rerender ? "foto opnieuw omzetten" : "zonder herstart");
  if (restart) {
    restartReq = true;
    return Change::Restart;
  }
  rerenderReq = rerenderReq || rerender;
  applyReq = true;
  return rerender ? Change::Rerender : Change::Apply;
}

void requestFetch(bool previous) {
  fetchReq = true;
  prevReq = previous;
}

const uint8_t *photoForPublish(size_t &len, uint32_t &version) {
  len = photoLen;
  version = photoVersion;
  return photo;
}

static void handlePrev() {
  if (!allowed()) return;
  requestFetch(true);
  page("Vorige foto", "De fotolijst haalt de vorige foto nog eens op. Na ongeveer een kwart minuut "
                      "begint het scherm te verversen.");
}

static void handleNow() {
  if (!allowed()) return;
  requestFetch(false);
  page("Nieuwe foto", "De fotolijst haalt nu een nieuwe foto op. Na ongeveer een kwart minuut "
                      "begint het scherm te verversen.");
}

// Captive portal: telefoons openen dan vanzelf de instellingenpagina.
static void handleNotFound() {
  logf("web: %s %s\n", server.method() == HTTP_POST ? "POST" : "GET", server.uri().c_str());
  if (apOn && server.hostHeader() != WiFi.softAPIP().toString()) {
    server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
    server.send(302, "text/plain", "");
    return;
  }
  server.send(404, "text/plain", "niet gevonden");
}

static void handlePhoto() {
  if (!allowed()) return;
  if (!photo) {
    server.send(404, "text/plain", "geen foto");
    return;
  }
  server.sendHeader("Cache-Control", "no-cache");
  server.send_P(200, "image/jpeg", (const char *)photo, photoLen);
}

static void task(void *) {
  for (;;) {
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (apOn) dns.processNextRequest();
    server.handleClient();
    xSemaphoreGive(mutex);
    ha::loop();   // MQTT: neemt zelf de lock waar nodig
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void lock() { xSemaphoreTake(mutex, portMAX_DELAY); }
void unlock() { xSemaphoreGive(mutex); }

void publishPhoto(uint8_t *jpeg, size_t len) {
  lock();
  free(photo);
  photo = jpeg;
  photoLen = jpeg ? len : 0;
  photoVersion++;
  unlock();
}

void dropPhoto() { publishPhoto(nullptr, 0); }

void begin(Settings *settings, Status *st) {
  cfg = settings;
  status = st;
  mutex = xSemaphoreCreateMutex();
  server.on("/", HTTP_GET, handleRoot);
  server.on("/photo.jpg", HTTP_GET, handlePhoto);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/now", HTTP_POST, handleNow);
  server.on("/prev", HTTP_POST, handlePrev);
  server.onNotFound(handleNotFound);
  Network.begin();   // lwIP moet draaien voordat de server een socket opent
  server.begin();
  ha::begin(settings, st);
  xTaskCreatePinnedToCore(task, "web", 8192, nullptr, 1, nullptr, 0);
}

void startAccessPoint() {
  if (apOn) return;
  lock();
  WiFi.mode(WIFI_AP_STA);   // wifipunt en (eventueel) verbinding met het thuisnetwerk tegelijk
  scanNetworks();
  WiFi.softAP(apName().c_str(), cfg->apPassword.c_str());
  dns.start(53, "*", WiFi.softAPIP());
  apOn = true;
  unlock();
  logf("wifipunt '%s' actief op %s\n", apName().c_str(), WiFi.softAPIP().toString().c_str());
}

void stopAccessPoint() {
  if (!apOn) return;
  lock();
  dns.stop();
  WiFi.softAPdisconnect(true);
  apOn = false;
  unlock();
  logf("wifipunt uit\n");
}

bool accessPointActive() { return apOn; }

bool takeRestartRequest() {
  bool r = restartReq;
  restartReq = false;
  return r;
}

bool takeApplyRequest(bool &rerender) {
  if (!applyReq) return false;
  rerender = rerenderReq;
  applyReq = rerenderReq = false;
  return true;
}

const uint8_t *photoData(size_t &len) {
  len = photoLen;
  return photo;
}

bool takeFetchRequest(bool &previous) {
  bool r = fetchReq;
  previous = prevReq;
  fetchReq = prevReq = false;
  return r;
}

}  // namespace webui
