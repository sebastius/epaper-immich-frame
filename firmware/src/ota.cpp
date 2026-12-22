#include "ota.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <NetworkClientSecure.h>

#include "log.h"
#include "version.h"

namespace ota {

static const char *REPO = "sebastius/epaper-immich-frame";

String assetName() { return String("firmware-") + FW_ENV + ".bin"; }

bool latest(Release &r, String &err) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(client, String("https://api.github.com/repos/") + REPO + "/releases/latest")) {
    err = "GitHub niet bereikbaar";
    return false;
  }
  http.setUserAgent("epaper-immich-frame");
  http.addHeader("Accept", "application/vnd.github+json");
  const int code = http.GET();
  if (code != 200) {
    err = code == 404 ? String("nog geen release op GitHub") : "GitHub: " + (code > 0 ? "HTTP " + String(code) : http.errorToString(code));
    http.end();
    return false;
  }
  JsonDocument filter;
  filter["tag_name"] = true;
  filter["html_url"] = true;
  filter["assets"][0]["name"] = true;
  filter["assets"][0]["browser_download_url"] = true;
  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (e) {
    err = "GitHub: onleesbaar antwoord";
    return false;
  }
  r.version = doc["tag_name"] | "";
  if (r.version.startsWith("v")) r.version.remove(0, 1);
  r.page = doc["html_url"] | "";
  r.binUrl = "";
  const String want = assetName();
  for (JsonObject a : doc["assets"].as<JsonArray>())
    if (want == (const char *)(a["name"] | "")) r.binUrl = a["browser_download_url"] | "";
  return r.version.length() > 0;
}

bool newer(const String &a, const String &b) {
  int pa = 0, pb = 0;
  for (int part = 0; part < 4; part++) {
    long na = 0, nb = 0;
    while (pa < (int)a.length() && isdigit((unsigned char)a[pa])) na = na * 10 + (a[pa++] - '0');
    while (pb < (int)b.length() && isdigit((unsigned char)b[pb])) nb = nb * 10 + (b[pb++] - '0');
    if (na != nb) return na > nb;
    if (pa < (int)a.length()) pa++;   // de punt
    if (pb < (int)b.length()) pb++;
  }
  return false;
}

static void (*progressCb)(int) = nullptr;

bool install(const String &url, String &err, void (*progress)(int)) {
  NetworkClientSecure client;
  client.useBuiltinCACertBundle();
  client.setTimeout(30);
  progressCb = progress;
  httpUpdate.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);   // GitHub stuurt door naar een CDN
  httpUpdate.rebootOnUpdate(true);
  httpUpdate.onProgress([](int done, int total) {
    static int last = -1;
    const int pct = total > 0 ? (int)(100LL * done / total) : 0;
    if (pct / 10 != last / 10) logf("update: %d%%\n", pct);
    last = pct;
    if (progressCb) progressCb(pct);
  });
  logf("update downloaden: %s\n", url.c_str());
  t_httpUpdate_return r = httpUpdate.update(client, url);
  err = r == HTTP_UPDATE_NO_UPDATES ? String("geen update") : httpUpdate.getLastErrorString();
  return false;   // bij succes is hij al herstart
}

}  // namespace ota
