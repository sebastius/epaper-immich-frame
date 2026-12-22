#include "settings.h"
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
  p.end();
}

String apName() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[24];
  snprintf(buf, sizeof buf, "Fotolijst-%02X%02X", mac[4], mac[5]);
  return buf;
}
