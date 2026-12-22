#include "webui.h"

#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>

#include "board.h"
#include "log.h"

namespace webui {

static WebServer server(80);
static DNSServer dns;
static Settings *cfg = nullptr;
static Status *status = nullptr;
static volatile bool apOn = false;
static volatile bool restartReq = false, fetchReq = false;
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

// Omschrijving van een rotatie, gezien vanuit hoe het paneel van zichzelf staat.
static String rotationLabel(int r) {
  bool viewPortrait = ((r == 90 || r == 270) ? PANEL_W : PANEL_H) > ((r == 90 || r == 270) ? PANEL_H : PANEL_W);
  String s = viewPortrait ? "Staand" : "Liggend";
  if (r >= 180) s += " (180&deg; gedraaid)";
  return s;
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

static void handleRoot() {
  logf("web: GET /\n");
  const Settings &s = *cfg;
  String h;
  h.reserve(8000);
  h += "<!DOCTYPE html><html lang=nl><head><meta charset=utf-8>"
       "<meta name=viewport content='width=device-width,initial-scale=1'><title>Fotolijst</title>";
  if (status->activity.length()) h += "<meta http-equiv=refresh content=10>";   // klaar? dan nieuwe foto
  h += "<style>";
  h += CSS;
  h += "</style></head><body><h1>Fotolijst</h1>";

  // Status
  h += "<fieldset><legend>Status</legend><table>";
  h += "<tr><td>Lijst</td><td>" + esc(BOARD_NAME) + "</td></tr>";
  if (WiFi.status() == WL_CONNECTED)
    h += "<tr><td>Wifi</td><td>" + esc(WiFi.SSID()) + " (" + WiFi.localIP().toString() + ", " +
         String(WiFi.RSSI()) + " dBm)</td></tr>";
  else
    h += "<tr><td>Wifi</td><td>niet verbonden</td></tr>";
  String ago = status->lastMillis ? " (" + String((millis() - status->lastMillis) / 60000) + " min geleden)" : "";
  h += "<tr><td>Laatste foto</td><td class=" + String(status->lastOk ? "ok" : "err") + ">" +
       esc(status->lastResult) + ago + "</td></tr>";
  if (status->batteryVolts > 0)
    h += "<tr><td>Accu</td><td>ca. " + String(status->batteryVolts, 2) + " V</td></tr>";
  if (status->activity.length())
    h += "<tr><td>Nu bezig</td><td>" + esc(status->activity) + "&hellip;</td></tr>";
  h += "</table>";
  if (photo) {
    h += "<p><a href=/photo.jpg><img src=\"/photo.jpg?v=" + String(photoVersion) +
         "\" alt=\"de foto op het scherm\"></a></p>";
  }
  if (status->photoId.length()) {
    h += "<p>" + esc(status->photoName);
    if (status->photoDate.length()) h += (status->photoName.length() ? ", " : "") + esc(status->photoDate);
    h += " &middot; <a target=_blank href=\"" + esc(cfg->immichUrl) + "/photos/" + esc(status->photoId) +
         "\">in Immich openen</a></p>";
  }
  h += "<form method=post action=/now><button>Nu een nieuwe foto</button></form></fieldset>";

  h += "<form method=post action=/save>";

  // Wifi
  h += "<fieldset><legend>Wifi</legend><label>Netwerk (alleen 2,4 GHz)</label>"
       "<input name=ssid list=nets required value=\"" + esc(s.wifiSsid) + "\"><datalist id=nets>" +
       scanOptions + "</datalist><label>Wachtwoord</label>" + secretField("pass", s.wifiPass) + "</fieldset>";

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
  for (int r : {0, 90, 180, 270}) h += option(String(r), rotationLabel(r), s.rotation == r);
  h += "</select><div class=hint>Staat het beeld op zijn kop, kies dan dezelfde stand &ldquo;180&deg; gedraaid&rdquo;.</div>";
  h += "<label>Foto's die niet in die stand passen</label><select name=fit>";
  h += option("crop", "bijsnijden zodat het scherm vol is", !s.contain);
  h += option("contain", "helemaal tonen, met witte randen", s.contain);
  h += "</select><label><input type=checkbox name=match value=1" + String(s.onlyMatching ? " checked" : "") +
       "> Liefst foto's in dezelfde stand als het lijstje</label>";
  h += "<label>Nieuwe foto</label><select name=refresh>";
  const uint32_t refreshes[] = {600, 1800, 3600, 3 * 3600, 6 * 3600, 12 * 3600, 86400};
  const char *refreshLabels[] = {"elke 10 minuten", "elk half uur", "elk uur", "elke 3 uur",
                                 "elke 6 uur", "elke 12 uur", "elke dag"};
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
  server.send(200, "text/html; charset=utf-8", h);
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

  if (!s.immichUrl.startsWith("http://") && !s.immichUrl.startsWith("https://")) {
    logf("web: niet opgeslagen, adres begint niet met http(s)://\n");
    page("Niet opgeslagen", "Het Immich-adres moet met https:// of http:// beginnen.");
    return;
  }
  if (s.wifiSsid.isEmpty() || s.immichKey.isEmpty() || s.immichAlbum.isEmpty()) {
    logf("web: niet opgeslagen, verplicht veld leeg (wifi %d, sleutel %d, album %d)\n", s.wifiSsid.isEmpty(),
         s.immichKey.isEmpty(), s.immichAlbum.isEmpty());
    page("Niet opgeslagen", "Vul in elk geval het wifi-netwerk, de API-sleutel en het album in.");
    return;
  }
  saveSettings(s);   // *cfg laten staan: de hoofdtaak gebruikt het misschien; na de herstart geldt het
  logf("instellingen opgeslagen via de webinterface\n");
  page("Opgeslagen",
       String(status->activity.length() ? "Zodra de lijst klaar is met " + esc(status->activity) + ": " : "") +
       "De fotolijst start opnieuw, maakt verbinding met &ldquo;" + esc(s.wifiSsid) +
           "&rdquo; en haalt een foto op. Dat duurt ongeveer een minuut. Lukt het niet, dan "
           "verschijnen de instructies weer op het scherm.");
  restartReq = true;
}

static void handleNow() {
  fetchReq = true;
  page("Nieuwe foto", "De fotolijst haalt nu een nieuwe foto op. Na ongeveer een halve minuut "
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
  server.onNotFound(handleNotFound);
  Network.begin();   // lwIP moet draaien voordat de server een socket opent
  server.begin();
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

bool takeFetchRequest() {
  bool r = fetchReq;
  fetchReq = false;
  return r;
}

}  // namespace webui
