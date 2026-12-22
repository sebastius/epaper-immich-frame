#include "photos.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <esp_heap_caps.h>

#include "board.h"
#include "imaging.h"
#include "log.h"

#include <Preferences.h>
#include <vector>

namespace photos {

static constexpr int MAX_DOWNLOADS = 6;      // per ophaalbeurt, om een passende stand te vinden
static constexpr int RECENT = 30;           // zoveel recent getoonde foto's overslaan
// In RTC-geheugen, zodat de lijst een diepe slaap overleeft.
RTC_DATA_ATTR static char recent[RECENT][40];
RTC_DATA_ATTR static int recentNext = 0;
RTC_DATA_ATTR static int historyBack = 0;    // 0 = de nieuwste getoonde foto staat op het scherm
static constexpr int BLOCKED_MAX = 60;      // zoveel "nooit meer tonen"-foto's onthouden

// ------------------------------------------------------------ HTTP

// Groeiende buffer in PSRAM als doel voor HTTPClient::writeToStream.
class Buffer : public Stream {
 public:
  uint8_t *data = nullptr;
  size_t len = 0, cap = 0;
  ~Buffer() { free(data); }
  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    if (len + n > cap) {
      size_t nc = cap ? cap : 64 * 1024;
      while (nc < len + n) nc *= 2;
      uint8_t *d = (uint8_t *)heap_caps_realloc(data, nc, MALLOC_CAP_SPIRAM);
      if (!d) return 0;
      data = d;
      cap = nc;
    }
    memcpy(data + len, p, n);
    len += n;
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
};

struct Response {
  int code = 0;
  String contentType;
  Buffer body;
};

static bool request(const String &url, const char *method, const String &apiKey,
                    const String &jsonBody, Response &r) {
  bool https = url.startsWith("https://");
  NetworkClientSecure secure;
  NetworkClient plain;
  if (https) secure.useBuiltinCACertBundle();   // certificaat van de server echt controleren
  HTTPClient http;
  http.setTimeout(30000);
  http.setReuse(false);
  if (!http.begin(https ? (NetworkClient &)secure : plain, url)) {
    r.code = -1;
    return false;
  }
  const char *keys[] = {"Content-Type"};
  http.collectHeaders(keys, 1);
  if (apiKey.length()) http.addHeader("x-api-key", apiKey);
  if (jsonBody.length()) http.addHeader("Content-Type", "application/json");
  r.code = http.sendRequest(method, jsonBody);
  if (r.code > 0) {
    r.contentType = http.header("Content-Type");
    if (r.code == 200) http.writeToStream(&r.body);
  }
  http.end();
  return r.code == 200;
}

static String httpError(const Response &r) {
  if (r.code > 0) return "HTTP " + String(r.code);
  return HTTPClient::errorToString(r.code);
}

// ------------------------------------------------------------ Immich

static bool looksLikeId(const String &v) { return v.length() == 36 && v[8] == '-' && v[13] == '-'; }

static String urlEncode(const String &v) {
  String o;
  for (unsigned char c : v) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else {
      char b[4];
      snprintf(b, sizeof b, "%%%02X", c);
      o += b;
    }
  }
  return o;
}

// "a, b ,c" -> {"a", "b", "c"}
static std::vector<String> splitList(const String &text) {
  std::vector<String> out;
  int start = 0;
  while (start <= (int)text.length()) {
    int comma = text.indexOf(',', start);
    if (comma < 0) comma = text.length();
    String part = text.substring(start, comma);
    part.trim();
    if (part.length()) out.push_back(part);
    start = comma + 1;
  }
  return out;
}

static String forbidden(const Response &r, const char *permission) {
  return r.code == 403 ? String("de API-sleutel mist het recht ") + permission : httpError(r);
}

// --- albums

struct Album {
  String id;
  int count = 0;
};
static std::vector<Album> albums;
static String albumsFor;   // voor welke URL en namen de lijst geldt

static bool resolveAlbums(const Settings &s, String &err) {
  const String key = s.immichUrl + "|" + s.immichAlbum;
  if (albumsFor == key && !albums.empty()) return true;
  albums.clear();
  std::vector<String> names = splitList(s.immichAlbum);
  if (names.empty()) {
    err = "geen album ingesteld";
    return false;
  }
  JsonDocument all;   // eigen en gedeelde albums samen
  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["albumName"] = true;
  filter[0]["assetCount"] = true;
  bool listed = false;
  for (const String &name : names) {
    if (looksLikeId(name)) {
      albums.push_back({name, 1});
      continue;
    }
    if (!listed) {
      for (const char *q : {"/api/albums", "/api/albums?shared=true"}) {
        Response r;
        if (!request(s.immichUrl + q, "GET", s.immichKey, "", r)) {
          err = "albums opvragen: " + forbidden(r, "album.read");
          return false;
        }
        JsonDocument doc;
        if (deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter))) continue;
        for (JsonObject a : doc.as<JsonArray>()) all.add(a);
      }
      listed = true;
    }
    bool found = false;
    for (JsonObject a : all.as<JsonArray>()) {
      if (name == (const char *)(a["albumName"] | "")) {
        albums.push_back({a["id"].as<String>(), a["assetCount"] | 0});
        logf("album '%s' gevonden (%d foto's)\n", name.c_str(), a["assetCount"] | 0);
        found = true;
        break;
      }
    }
    if (!found) {
      err = "album '" + name + "' niet gevonden";
      albums.clear();
      return false;
    }
  }
  albumsFor = key;
  return true;
}

// Willekeurig album, naar verhouding van het aantal foto's.
static const Album &pickAlbum() {
  long total = 0;
  for (auto &a : albums) total += std::max(1, a.count);
  long r = esp_random() % std::max(1L, total);
  for (auto &a : albums) {
    r -= std::max(1, a.count);
    if (r < 0) return a;
  }
  return albums.front();
}

// --- personen

static std::vector<String> personIds;
static String peopleFor;

static bool resolvePeople(const Settings &s, String &err) {
  const String key = s.immichUrl + "|" + s.people;
  if (peopleFor == key && !personIds.empty()) return true;
  personIds.clear();
  std::vector<String> names = splitList(s.people);
  if (names.empty()) {
    err = "geen personen ingesteld";
    return false;
  }
  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["name"] = true;
  for (const String &name : names) {
    Response r;
    if (!request(s.immichUrl + "/api/search/person?name=" + urlEncode(name), "GET", s.immichKey, "", r)) {
      err = "personen zoeken: " + forbidden(r, "person.read");
      return false;
    }
    JsonDocument doc;
    deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter));
    String id;
    for (JsonObject p : doc.as<JsonArray>()) {   // liefst precies die naam, anders de eerste
      if (id.isEmpty()) id = p["id"].as<String>();
      if (name.equalsIgnoreCase((const char *)(p["name"] | ""))) {
        id = p["id"].as<String>();
        break;
      }
    }
    if (id.isEmpty()) {
      err = "persoon '" + name + "' niet gevonden";
      personIds.clear();
      return false;
    }
    personIds.push_back(id);
  }
  peopleFor = key;
  return true;
}

// --- kandidaten

static int portraitFromExif(JsonObject e) {
  int w = e["exifImageWidth"] | 0, h = e["exifImageHeight"] | 0;
  if (!w || !h) return -1;
  int o = e["orientation"].is<const char *>() ? atoi(e["orientation"].as<const char *>())
                                              : (e["orientation"] | 1);
  if (o >= 5 && o <= 8) std::swap(w, h);
  return h > w;
}

struct Candidate {
  Meta meta;
  int portrait = -1;   // -1 = onbekend, 0 = liggend, 1 = staand
};

static Candidate candidate(JsonObject a) {
  Candidate c;
  c.meta.id = a["id"].as<String>();
  c.meta.name = a["originalFileName"] | "";
  c.portrait = portraitFromExif(a["exifInfo"]);
  const char *d = a["exifInfo"]["dateTimeOriginal"] | (a["fileCreatedAt"] | "");
  if (strlen(d) >= 10) {   // "2023-08-12T..."
    c.meta.taken = String(d).substring(0, 10);
    c.meta.date = c.meta.taken.substring(8, 10) + "-" + c.meta.taken.substring(5, 7) + "-" + c.meta.taken.substring(0, 4);
  }
  const char *city = a["exifInfo"]["city"] | "", *state = a["exifInfo"]["state"] | "",
             *country = a["exifInfo"]["country"] | "";
  c.meta.place = city[0] ? city : state[0] ? state : country;
  return c;
}

static void assetFilter(JsonObject f) {
  f["id"] = true;
  f["type"] = true;
  f["originalFileName"] = true;
  f["fileCreatedAt"] = true;
  JsonObject e = f["exifInfo"].to<JsonObject>();
  for (const char *k : {"exifImageWidth", "exifImageHeight", "orientation", "dateTimeOriginal", "city", "state",
                        "country"})
    e[k] = true;
}

static bool randomSearch(const Settings &s, const String &extra, std::vector<Candidate> &out, Response &r) {
  JsonDocument filter;
  assetFilter(filter[0].to<JsonObject>());
  String body = "{\"type\":\"IMAGE\",\"size\":40,\"withExif\":true" + extra + "}";
  JsonDocument doc;
  if (!request(s.immichUrl + "/api/search/random", "POST", s.immichKey, body, r) ||
      deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter)))
    return false;
  for (JsonObject a : doc.as<JsonArray>()) out.push_back(candidate(a));
  return true;
}

static bool fromAlbums(const Settings &s, std::vector<Candidate> &out, String &err) {
  if (!resolveAlbums(s, err)) return false;
  const Album &album = pickAlbum();
  Response r;
  if (randomSearch(s, ",\"albumIds\":[\"" + album.id + "\"]", out, r)) return true;
  // Oudere Immich-versies: alle foto's van het album ophalen.
  logf("search/random gaf %s, val terug op het album\n", httpError(r).c_str());
  JsonDocument f2;
  assetFilter(f2["assets"][0].to<JsonObject>());
  Response r2;
  if (!request(s.immichUrl + "/api/albums/" + album.id, "GET", s.immichKey, "", r2)) {
    err = "album opvragen: " + forbidden(r2, "album.read");
    return false;
  }
  JsonDocument d2;
  if (deserializeJson(d2, r2.body.data, r2.body.len, DeserializationOption::Filter(f2))) {
    err = "album: onleesbaar antwoord";
    return false;
  }
  for (JsonObject a : d2["assets"].as<JsonArray>())
    if (a["type"] == "IMAGE") out.push_back(candidate(a));
  for (size_t i = out.size(); i > 1; i--) std::swap(out[i - 1], out[esp_random() % i]);
  return true;
}

// Herinneringen van vandaag ("op deze dag"); leeg als er geen zijn.
static bool fromMemories(const Settings &s, std::vector<Candidate> &out, String &err) {
  time_t now = time(nullptr);
  if (now < 1700000000) {
    err = "klok nog niet gezet";
    return false;
  }
  struct tm lt;
  localtime_r(&now, &lt);
  char day[32];
  strftime(day, sizeof day, "%Y-%m-%dT12:00:00.000Z", &lt);
  JsonDocument filter;
  filter[0]["type"] = true;
  assetFilter(filter[0]["assets"][0].to<JsonObject>());
  Response r;
  if (!request(s.immichUrl + "/api/memories?for=" + urlEncode(day), "GET", s.immichKey, "", r)) {
    err = "herinneringen: " + forbidden(r, "memory.read");
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter))) {
    err = "herinneringen: onleesbaar antwoord";
    return false;
  }
  for (JsonObject m : doc.as<JsonArray>())
    for (JsonObject a : m["assets"].as<JsonArray>())
      if (a["type"] == "IMAGE") out.push_back(candidate(a));
  for (size_t i = out.size(); i > 1; i--) std::swap(out[i - 1], out[esp_random() % i]);
  return true;
}

static bool candidates(const Settings &s, std::vector<Candidate> &out, String &err, String &warning) {
  Response r;
  switch (s.source) {
    case 1:
      if (randomSearch(s, ",\"isFavorite\":true", out, r)) return true;
      err = "favorieten: " + forbidden(r, "asset.read");
      return false;
    case 2: {
      if (!resolvePeople(s, err)) return false;
      const String &id = personIds[esp_random() % personIds.size()];
      if (randomSearch(s, ",\"personIds\":[\"" + id + "\"]", out, r)) return true;
      err = "foto's van personen: " + forbidden(r, "asset.read");
      return false;
    }
    case 3: {
      String why;
      if (fromMemories(s, out, why) && !out.empty()) return true;
      warning = why.length() ? why : String("geen herinneringen voor vandaag");
      warning += "; foto uit het album";
      out.clear();
      return fromAlbums(s, out, err);
    }
    default:
      return fromAlbums(s, out, err);
  }
}

// --- gezichten

static void loadFaces(const Settings &s, Meta &m, String &warning) {
  m.hasFaces = false;
  JsonDocument filter;
  for (const char *k : {"boundingBoxX1", "boundingBoxX2", "boundingBoxY1", "boundingBoxY2", "imageWidth", "imageHeight"})
    filter[0][k] = true;
  Response r;
  if (!request(s.immichUrl + "/api/faces?id=" + m.id, "GET", s.immichKey, "", r)) {
    if (r.code == 403) warning = "de API-sleutel mist het recht face.read (bijsnijden op gezichten)";
    return;
  }
  JsonDocument doc;
  if (deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter))) return;
  float x0 = 1, y0 = 1, x1 = 0, y1 = 0;
  for (JsonObject f : doc.as<JsonArray>()) {
    const float w = f["imageWidth"] | 0, h = f["imageHeight"] | 0;
    if (w <= 0 || h <= 0) continue;
    x0 = std::min(x0, (f["boundingBoxX1"] | 0) / w);
    y0 = std::min(y0, (f["boundingBoxY1"] | 0) / h);
    x1 = std::max(x1, (f["boundingBoxX2"] | 0) / w);
    y1 = std::max(y1, (f["boundingBoxY2"] | 0) / h);
  }
  if (x1 > x0 && y1 > y0) {
    m.hasFaces = true;
    m.fx0 = x0, m.fy0 = y0, m.fx1 = x1, m.fy1 = y1;
  }
}

// --- geschiedenis en bloklijst

static bool isRecent(const String &id) {
  for (int i = 0; i < RECENT; i++)
    if (id == recent[i]) return true;
  return false;
}

static void remember(const String &id) {
  strlcpy(recent[recentNext], id.c_str(), sizeof recent[0]);
  recentNext = (recentNext + 1) % RECENT;
}

static String blocked;   // ids met komma's, uit NVS
static bool blockedLoaded = false;

static void loadBlocked() {
  if (blockedLoaded) return;
  Preferences p;
  p.begin("fotolijst", true);
  blocked = p.getString("blocked", "");
  p.end();
  blockedLoaded = true;
}

static bool isBlocked(const String &id) {
  loadBlocked();
  return blocked.indexOf(id) >= 0;
}

static void block(const String &id) {
  loadBlocked();
  if (isBlocked(id)) return;
  blocked = blocked.length() ? blocked + "," + id : id;
  while (blocked.length() > BLOCKED_MAX * 37) blocked.remove(0, blocked.indexOf(',') + 1);   // oudste eruit
  Preferences p;
  p.begin("fotolijst", false);
  p.putString("blocked", blocked);
  p.end();
}

// ------------------------------------------------------------ omzetten

bool renderJpeg(const Settings &s, const uint8_t *jpeg, size_t len, const Meta *meta, uint8_t *frame,
                String &err, const img::Target *target) {
  int w, h;
  if (!img::jpegSize(jpeg, len, w, h)) {
    err = "geen bruikbare JPEG";
    return false;
  }
  const img::Target t = target ? *target : img::Target{PANEL_W, PANEL_H, s.rotation, PALETTE, PALETTE_N};
  const img::Fit fit = s.contain ? img::Fit::Contain : img::Fit::Fill;

  // Waar bijsnijden: standaard iets boven het midden (hoofden); met gezichten daarop gericht.
  float cx = 0.5f, cy = 0.35f;
  if (s.faces && meta && meta->hasFaces && fit == img::Fit::Fill) {
    int vw, vh;
    img::viewSize(t, vw, vh);
    const float target = (float)vw / vh, have = (float)w / h;
    const float fcx = (meta->fx0 + meta->fx1) / 2, fcy = (meta->fy0 + meta->fy1) / 2;
    if (have > target) {   // te breed: links/rechts eraf
      const float cw = target / have;
      cx = constrain((fcx - cw / 2) / (1 - cw), 0.0f, 1.0f);
    } else if (have < target) {   // te hoog: boven/onder eraf; gezichten iets boven het midden
      const float ch = have / target;
      cy = constrain((fcy - ch * 0.4f) / (1 - ch), 0.0f, 1.0f);
    }
  }

  int minW, minH;
  img::neededSize(t, fit, w, h, minW, minH);
  uint32_t t0 = millis();
  img::Image im;
  if (!img::decodeJpeg(jpeg, len, minW, minH, im)) {
    err = "decoderen mislukt (geheugen?)";
    return false;
  }
  uint32_t t1 = millis();
  img::Params p{s.saturation, s.contrast, s.brightness, s.warmth};
  bool ok = img::render(im, t, fit, cx, cy, p, frame);
  logf("foto %dx%d -> %dx%d: decoderen %lu ms, omzetten %lu ms%s\n", w, h, im.w, im.h, (unsigned long)(t1 - t0),
       (unsigned long)(millis() - t1), (cx != 0.5f || cy != 0.35f) ? ", op gezichten" : "");
  img::freeImage(im);
  if (!ok) err = "omzetten mislukt (geheugen?)";
  return ok;
}

// Preview downloaden, gezichten erbij, omzetten; vult res bij succes.
static bool showCandidate(const Settings &s, Candidate &c, Response &r, uint8_t *frame, Result &res,
                          void (*progress)(const char *)) {
  if (s.faces && !s.contain) loadFaces(s, c.meta, res.warning);
  if (progress) progress("foto omzetten");
  if (!renderJpeg(s, r.body.data, r.body.len, &c.meta, frame, res.message)) return false;
  res.ok = true;
  res.meta = c.meta;
  res.jpeg = r.body.data;   // eigendom overnemen, zodat de webinterface hem kan tonen
  res.jpegLen = r.body.len;
  r.body.data = nullptr;
  return true;
}

static bool download(const Settings &s, const String &id, Response &r, String &err) {
  if (!request(s.immichUrl + "/api/assets/" + id + "/thumbnail?size=preview", "GET", s.immichKey, "", r)) {
    err = "foto downloaden: " + forbidden(r, "asset.view");
    return false;
  }
  if (r.contentType.indexOf("webp") >= 0) {
    err = "Immich levert WebP-previews; zet bij Image Settings het preview-formaat op JPEG";
    return false;
  }
  return true;
}

static Result fromImmich(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  auto say = [&](const char *what) {
    if (progress) progress(what);
  };
  say("foto's zoeken");
  Result res;
  String err;
  std::vector<Candidate> list;
  if (!candidates(s, list, err, res.warning)) {
    res.message = err;
    return res;
  }
  // Nooit-meer-tonen eruit.
  list.erase(std::remove_if(list.begin(), list.end(), [](const Candidate &c) { return isBlocked(c.meta.id); }),
             list.end());
  if (list.empty()) {
    res.message = "geen foto's gevonden";
    return res;
  }

  img::Target t{PANEL_W, PANEL_H, s.rotation, PALETTE, PALETTE_N};
  int vw, vh;
  img::viewSize(t, vw, vh);
  const int want = vh > vw;   // staand lijstje: liefst staande foto's
  // Volgorde: nieuw en passend, dan nieuw en onbekend, dan recent; niet-passende achteraan.
  auto rank = [&](const Candidate &c) {
    int r = isRecent(c.meta.id) ? 2 : 0;
    if (s.onlyMatching && c.portrait >= 0 && c.portrait != want) r += 4;
    else if (s.onlyMatching && c.portrait < 0) r += 1;
    return r;
  };
  std::stable_sort(list.begin(), list.end(), [&](const Candidate &a, const Candidate &b) { return rank(a) < rank(b); });

  int downloads = 0;
  for (auto &c : list) {
    if (downloads >= MAX_DOWNLOADS) break;
    downloads++;
    say("foto downloaden");
    Response r;
    if (!download(s, c.meta.id, r, res.message)) {
      if (res.message.startsWith("Immich levert WebP")) return res;
      continue;
    }
    int w, h;
    if (!img::jpegSize(r.body.data, r.body.len, w, h)) {
      res.message = "foto " + c.meta.id + " is geen bruikbare JPEG (" + r.contentType + ")";
      continue;
    }
    const bool portrait = h > w;
    if (s.onlyMatching && (int)portrait != want && downloads < MAX_DOWNLOADS) continue;
    if (!showCandidate(s, c, r, frame, res, progress)) continue;
    remember(c.meta.id);
    historyBack = 0;
    res.message = String(portrait ? "staande" : "liggende") + " foto " + c.meta.id.substring(0, 8);
    return res;
  }
  if (res.message.isEmpty()) res.message = "geen geschikte foto gevonden";
  return res;
}

// ------------------------------------------------------------ publiek

Result fetchPrevious(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  Result res;
  const int back = historyBack + 1;
  const char *id = back < RECENT ? recent[(recentNext - 1 - back + 2 * RECENT) % RECENT] : "";
  if (!id[0]) {
    res.message = "geen eerdere foto bekend";
    return res;
  }
  if (progress) progress("vorige foto opzoeken");
  JsonDocument filter;
  assetFilter(filter.to<JsonObject>());
  Response info;
  JsonDocument doc;
  if (!request(s.immichUrl + "/api/assets/" + id, "GET", s.immichKey, "", info) ||
      deserializeJson(doc, info.body.data, info.body.len, DeserializationOption::Filter(filter))) {
    res.message = "vorige foto opvragen: " + httpError(info);
    return res;
  }
  Candidate c = candidate(doc.as<JsonObject>());
  if (progress) progress("foto downloaden");
  Response r;
  if (!download(s, c.meta.id, r, res.message)) return res;
  if (!showCandidate(s, c, r, frame, res, progress)) return res;
  historyBack = back;
  res.message = "vorige foto " + c.meta.id.substring(0, 8) + " (" + String(back) + " terug)";
  return res;
}

Result fetchFrame(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  Result r;
  if (s.immichUrl.isEmpty()) r.message = "geen Immich-adres ingesteld";
  else if (s.immichKey.isEmpty()) r.message = "geen API-sleutel ingesteld";
  else r = fromImmich(s, frame, progress);
  return r;
}

bool neverShow(const Settings &s, const String &id, String &message) {
  if (id.isEmpty()) {
    message = "er staat geen foto op het scherm";
    return false;
  }
  block(id);   // hoe dan ook niet meer kiezen
  message = "foto " + id.substring(0, 8) + " komt niet meer terug";
  if (s.source != 0) return true;
  String err;
  if (!resolveAlbums(s, err)) return true;
  // Uit het album (of de albums) halen, zodat hij ook op andere lijsten niet meer komt.
  for (auto &a : albums) {
    Response r;
    if (!request(s.immichUrl + "/api/albums/" + a.id + "/assets", "DELETE", s.immichKey,
                 "{\"ids\":[\"" + id + "\"]}", r)) {
      message += r.code == 403 ? " (uit het album halen mag niet: de API-sleutel mist albumAsset.delete)"
                               : " (uit het album halen mislukt: " + httpError(r) + ")";
      return true;
    }
  }
  message += " en is uit het album gehaald";
  return true;
}

static const char *const MONTHS[] = {"januari", "februari", "maart",     "april",   "mei",      "juni",
                                     "juli",    "augustus", "september", "oktober", "november", "december"};

String captionText(const Meta &m, int mode) {
  if (mode == 0) return "";
  String date;
  if (m.taken.length() == 10) {
    const int month = m.taken.substring(5, 7).toInt();
    if (month >= 1 && month <= 12)
      date = String(m.taken.substring(8, 10).toInt()) + " " + MONTHS[month - 1] + " " + m.taken.substring(0, 4);
  }
  if (mode == 2 && m.place.length()) return date.length() ? m.place + " - " + date : m.place;
  return date;
}

}  // namespace photos
