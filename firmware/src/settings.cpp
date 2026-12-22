#include "settings.h"
#include "board.h"
#include "log.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_random.h>

static const char *NS = "fotolijst";

Settings loadSettings() {
  Settings s;
  Preferences p;
  p.begin(NS, false);
  s.wifiSsid = p.getString("ssid", "");
  s.wifiPass = p.getString("pass", "");
  s.immichUrl = p.getString("url", "");
  s.immichKey = p.getString("key", "");
  s.immichAlbum = p.getString("album", s.immichAlbum);
  s.refreshSeconds = p.getUInt("refresh", s.refreshSeconds);
  s.rotation = p.getInt("rot", s.rotation);
  s.onlyMatching = p.getBool("match", s.onlyMatching);
  s.contain = p.getBool("contain", s.contain);
  s.lowPower = p.getBool("lowpow", s.lowPower);
  s.saturation = p.getFloat("sat", s.saturation);
  s.contrast = p.getFloat("con", s.contrast);
  s.brightness = p.getFloat("bri", s.brightness);
  s.warmth = p.getFloat("warm", s.warmth);
  s.webPass = p.getString("webpass", "");
  s.hostname = p.getString("host", s.hostname);
  s.mqttHost = p.getString("mqhost", "");
  s.mqttPort = p.getUShort("mqport", s.mqttPort);
  s.mqttUser = p.getString("mquser", "");
  s.mqttPass = p.getString("mqpass", "");
  if (!validHostname(s.hostname)) s.hostname = "fotolijst";
  s.apPassword = p.getString("appass", "");
  if (s.apPassword.length() < 8) {
    // Zonder verwarrende tekens (0/O, 1/l/I), zodat hij goed van het scherm over te nemen is.
    const char *chars = "abcdefghjkmnpqrstuvwxyz23456789";
    s.apPassword = "";
    for (int i = 0; i < 10; i++) s.apPassword += chars[esp_random() % strlen(chars)];
    p.putString("appass", s.apPassword);
  }
  p.end();
  if (s.rotation != 0 && s.rotation != 90 && s.rotation != 180 && s.rotation != 270) s.rotation = 0;
  if (s.refreshSeconds < 180) s.refreshSeconds = 180;
  return s;
}

void saveSettings(const Settings &s) {
  Preferences p;
  if (!p.begin(NS, false)) logf("ERR instellingen: NVS niet te openen\n");
  if (!p.putString("ssid", s.wifiSsid)) logf("ERR instellingen: schrijven mislukt\n");
  p.putString("pass", s.wifiPass);
  p.putString("url", s.immichUrl);
  p.putString("key", s.immichKey);
  p.putString("album", s.immichAlbum);
  p.putUInt("refresh", s.refreshSeconds);
  p.putInt("rot", s.rotation);
  p.putBool("match", s.onlyMatching);
  p.putBool("contain", s.contain);
  p.putBool("lowpow", s.lowPower);
  p.putFloat("sat", s.saturation);
  p.putFloat("con", s.contrast);
  p.putFloat("bri", s.brightness);
  p.putFloat("warm", s.warmth);
  p.putString("webpass", s.webPass);
  p.putString("host", s.hostname);
  p.putString("mqhost", s.mqttHost);
  p.putUShort("mqport", s.mqttPort);
  p.putString("mquser", s.mqttUser);
  p.putString("mqpass", s.mqttPass);
  p.end();
}

String apName() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[24];
  snprintf(buf, sizeof buf, "Fotolijst-%02X%02X", mac[4], mac[5]);
  return buf;
}

bool validHostname(const String &h) {
  if (h.isEmpty() || h.length() > 32 || h[0] == '-' || h[h.length() - 1] == '-') return false;
  for (char c : h)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  return true;
}

const uint32_t REFRESH_OPTIONS[REFRESH_N] = {600, 1800, 3600, 3 * 3600, 6 * 3600, 12 * 3600, 86400};
const char *const REFRESH_LABELS[REFRESH_N] = {"elke 10 minuten", "elk half uur", "elk uur", "elke 3 uur",
                                               "elke 6 uur", "elke 12 uur", "elke dag"};

String rotationName(int r) {
  const bool turned = r == 90 || r == 270;
  const bool portrait = (turned ? PANEL_W : PANEL_H) > (turned ? PANEL_H : PANEL_W);
  String s = portrait ? "Staand" : "Liggend";
  if (r >= 180) s += " (180° gedraaid)";
  return s;
}
