#include "photos.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <esp_heap_caps.h>

#include "board.h"
#include "imaging.h"
#include "log.h"

namespace photos {

static constexpr int MAX_DOWNLOADS = 6;      // per ophaalbeurt, om een passende stand te vinden
static constexpr int RECENT = 30;           // zoveel recent getoonde foto's overslaan
// In RTC-geheugen, zodat de lijst een diepe slaap overleeft.
RTC_DATA_ATTR static char recent[RECENT][40];
RTC_DATA_ATTR static int recentNext = 0;
RTC_DATA_ATTR static int historyBack = 0;    // 0 = de nieuwste getoonde foto staat op het scherm
static String albumId, albumFor;            // gevonden album-id en voor welke naam/URL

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
  r.code = strcmp(method, "POST") == 0 ? http.POST(jsonBody) : http.GET();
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

static bool resolveAlbum(const Settings &s, String &err) {
  String key = s.immichUrl + "|" + s.immichAlbum;
  if (albumFor == key && albumId.length()) return true;
  albumId = "";
  if (looksLikeId(s.immichAlbum)) {
    albumId = s.immichAlbum;
    albumFor = key;
    return true;
  }
  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["albumName"] = true;
  filter[0]["assetCount"] = true;
  for (const char *q : {"/api/albums", "/api/albums?shared=true"}) {
    Response r;
    if (!request(s.immichUrl + q, "GET", s.immichKey, "", r)) {
      err = "albums opvragen: " + httpError(r);
      return false;
    }
    JsonDocument doc;
    if (deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter))) continue;
    for (JsonObject a : doc.as<JsonArray>()) {
      if (s.immichAlbum == (const char *)(a["albumName"] | "")) {
        albumId = a["id"].as<String>();
        albumFor = key;
        logf("album '%s' gevonden (%d foto's)\n", s.immichAlbum.c_str(), a["assetCount"] | 0);
        return true;
      }
    }
  }
  err = "album '" + s.immichAlbum + "' niet gevonden";
  return false;
}

static int portraitFromExif(JsonObject e);

struct Candidate {
  String id;
  int portrait = -1;   // -1 = onbekend, 0 = liggend, 1 = staand
  String name, date;
};

static Candidate candidate(JsonObject a) {
  Candidate c{a["id"].as<String>(), portraitFromExif(a["exifInfo"]), a["originalFileName"] | "", ""};
  const char *d = a["exifInfo"]["dateTimeOriginal"] | (a["fileCreatedAt"] | "");
  if (strlen(d) >= 10) {   // "2023-08-12T..." -> "12-08-2023"
    c.date = String(d + 8).substring(0, 2) + "-" + String(d + 5).substring(0, 2) + "-" + String(d).substring(0, 4);
  }
  return c;
}

// Uit exifInfo: staand of liggend (EXIF-oriëntatie 5..8 = gedraaid opgeslagen).
static int portraitFromExif(JsonObject e) {
  int w = e["exifImageWidth"] | 0, h = e["exifImageHeight"] | 0;
  if (!w || !h) return -1;
  int o = e["orientation"].is<const char *>() ? atoi(e["orientation"].as<const char *>())
                                              : (e["orientation"] | 1);
  if (o >= 5 && o <= 8) std::swap(w, h);
  return h > w;
}

static bool candidates(const Settings &s, std::vector<Candidate> &out, String &err) {
  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["exifInfo"]["exifImageWidth"] = true;
  filter[0]["exifInfo"]["exifImageHeight"] = true;
  filter[0]["exifInfo"]["orientation"] = true;
  filter[0]["exifInfo"]["dateTimeOriginal"] = true;
  filter[0]["originalFileName"] = true;
  filter[0]["fileCreatedAt"] = true;

  Response r;
  String body = "{\"albumIds\":[\"" + albumId + "\"],\"type\":\"IMAGE\",\"size\":40,\"withExif\":true}";
  JsonDocument doc;
  if (request(s.immichUrl + "/api/search/random", "POST", s.immichKey, body, r) &&
      !deserializeJson(doc, r.body.data, r.body.len, DeserializationOption::Filter(filter))) {
    for (JsonObject a : doc.as<JsonArray>())
      out.push_back(candidate(a));
    return true;
  }
  // Oudere Immich-versies: alle foto's van het album ophalen.
  logf("search/random gaf %s, val terug op het album\n", httpError(r).c_str());
  JsonDocument f2;
  f2["assets"][0]["id"] = true;
  f2["assets"][0]["type"] = true;
  f2["assets"][0]["exifInfo"] = filter[0]["exifInfo"];
  f2["assets"][0]["originalFileName"] = true;
  f2["assets"][0]["fileCreatedAt"] = true;
  Response r2;
  if (!request(s.immichUrl + "/api/albums/" + albumId, "GET", s.immichKey, "", r2)) {
    err = "album opvragen: " + httpError(r2);
    return false;
  }
  JsonDocument d2;
  if (deserializeJson(d2, r2.body.data, r2.body.len, DeserializationOption::Filter(f2))) {
    err = "album: onleesbaar antwoord";
    return false;
  }
  for (JsonObject a : d2["assets"].as<JsonArray>())
    if (a["type"] == "IMAGE") out.push_back(candidate(a));
  // willekeurige volgorde
  for (size_t i = out.size(); i > 1; i--) std::swap(out[i - 1], out[esp_random() % i]);
  return true;
}

static bool isRecent(const String &id) {
  for (int i = 0; i < RECENT; i++)
    if (id == recent[i]) return true;
  return false;
}

static void remember(const String &id) {
  strlcpy(recent[recentNext], id.c_str(), sizeof recent[0]);
  recentNext = (recentNext + 1) % RECENT;
}

bool renderJpeg(const Settings &s, const uint8_t *jpeg, size_t len, uint8_t *frame, String &err) {
  int w, h;
  if (!img::jpegSize(jpeg, len, w, h)) {
    err = "geen bruikbare JPEG";
    return false;
  }
  const img::Target t{PANEL_W, PANEL_H, s.rotation, PALETTE, PALETTE_N};
  const img::Fit fit = s.contain ? img::Fit::Contain : img::Fit::Fill;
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
  // Bij bijsnijden de bovenkant van de foto iets meer in beeld houden (hoofden).
  bool ok = img::render(im, t, fit, 0.5f, 0.35f, p, frame);
  logf("foto %dx%d -> %dx%d: decoderen %lu ms, omzetten %lu ms\n", w, h, im.w, im.h,
       (unsigned long)(t1 - t0), (unsigned long)(millis() - t1));
  img::freeImage(im);
  if (!ok) err = "omzetten mislukt (geheugen?)";
  return ok;
}

static Result fromImmich(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  auto say = [&](const char *what) {
    if (progress) progress(what);
  };
  say("album opzoeken");
  Result res;
  res.sleepSeconds = 300;
  String err;
  if (!resolveAlbum(s, err)) {
    res.message = err;
    return res;
  }
  std::vector<Candidate> list;
  if (!candidates(s, list, err)) {
    res.message = err;
    return res;
  }
  if (list.empty()) {
    res.message = "album is leeg";
    return res;
  }

  img::Target t{PANEL_W, PANEL_H, s.rotation, PALETTE, PALETTE_N};
  int vw, vh;
  img::viewSize(t, vw, vh);
  const int want = vh > vw;   // staand lijstje: liefst staande foto's
  // Volgorde: nieuw en passend, dan nieuw en onbekend, dan recent; niet-passende achteraan.
  auto rank = [&](const Candidate &c) {
    int r = isRecent(c.id) ? 2 : 0;
    if (s.onlyMatching && c.portrait >= 0 && c.portrait != want) r += 4;
    else if (s.onlyMatching && c.portrait < 0) r += 1;
    return r;
  };
  std::stable_sort(list.begin(), list.end(),
                   [&](const Candidate &a, const Candidate &b) { return rank(a) < rank(b); });

  int downloads = 0;
  for (auto &c : list) {
    if (downloads >= MAX_DOWNLOADS) break;
    Response r;
    downloads++;
    say("foto downloaden");
    if (!request(s.immichUrl + "/api/assets/" + c.id + "/thumbnail?size=preview", "GET",
                 s.immichKey, "", r)) {
      res.message = "foto downloaden: " + httpError(r);
      continue;
    }
    if (r.contentType.indexOf("webp") >= 0) {
      res.message = "Immich levert WebP-previews; zet bij Image Settings het preview-formaat op JPEG";
      return res;
    }
    int w, h;
    if (!img::jpegSize(r.body.data, r.body.len, w, h)) {
      res.message = "foto " + c.id + " is geen bruikbare JPEG (" + r.contentType + ")";
      continue;
    }
    const bool portrait = h > w;
    if (s.onlyMatching && (int)portrait != want && downloads < MAX_DOWNLOADS) continue;

    say("foto omzetten");
    if (!renderJpeg(s, r.body.data, r.body.len, frame, res.message)) continue;
    remember(c.id);
    historyBack = 0;
    res.ok = true;
    res.sleepSeconds = s.refreshSeconds;
    res.message = String(portrait ? "staande" : "liggende") + " foto " + c.id.substring(0, 8);
    res.id = c.id;
    res.jpeg = r.body.data;   // eigendom overnemen, zodat de webinterface hem kan tonen
    res.jpegLen = r.body.len;
    r.body.data = nullptr;
    res.name = c.name;
    res.date = c.date;
    return res;
  }
  if (res.message.isEmpty()) res.message = "geen geschikte foto gevonden";
  return res;
}

// ------------------------------------------------------------ publiek

Result fetchPrevious(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  Result res;
  res.sleepSeconds = s.refreshSeconds;   // daarna gewoon verder met nieuwe foto's
  const int back = historyBack + 1;
  const char *id = back < RECENT ? recent[(recentNext - 1 - back + 2 * RECENT) % RECENT] : "";
  if (!id[0]) {
    res.message = "geen eerdere foto bekend";
    return res;
  }
  if (progress) progress("vorige foto opzoeken");
  JsonDocument filter;
  filter["id"] = true;
  filter["originalFileName"] = true;
  filter["fileCreatedAt"] = true;
  filter["exifInfo"]["dateTimeOriginal"] = true;
  filter["exifInfo"]["exifImageWidth"] = true;
  filter["exifInfo"]["exifImageHeight"] = true;
  filter["exifInfo"]["orientation"] = true;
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
  if (!request(s.immichUrl + "/api/assets/" + c.id + "/thumbnail?size=preview", "GET", s.immichKey, "", r)) {
    res.message = "foto downloaden: " + httpError(r);
    return res;
  }
  if (progress) progress("foto omzetten");
  if (!renderJpeg(s, r.body.data, r.body.len, frame, res.message)) return res;
  historyBack = back;
  res.ok = true;
  res.message = "vorige foto " + c.id.substring(0, 8) + " (" + String(back) + " terug)";
  res.id = c.id;
  res.name = c.name;
  res.date = c.date;
  res.jpeg = r.body.data;
  res.jpegLen = r.body.len;
  r.body.data = nullptr;
  return res;
}

Result fetchFrame(const Settings &s, uint8_t *frame, void (*progress)(const char *)) {
  Result r;
  if (s.immichUrl.isEmpty()) r.message = "geen Immich-adres ingesteld";
  else if (s.immichKey.isEmpty()) r.message = "geen API-sleutel ingesteld";
  else r = fromImmich(s, frame, progress);
  return r;
}

}  // namespace photos
