// Instellingen, bewaard in flash (NVS). In te stellen via de webinterface.
#pragma once
#include <Arduino.h>

struct Settings {
  String wifiSsid, wifiPass;
  String immichUrl, immichKey, immichAlbum = "Fotolijst";

  uint32_t refreshSeconds = 3600;
  int rotation = 0;            // 0/90/180/270: hoe het beeld op het paneel gedraaid staat
  bool onlyMatching = true;    // liefst foto's in dezelfde stand als het lijstje
  bool contain = false;        // hele foto met witte randen i.p.v. bijsnijden
  bool lowPower = false;       // diepe slaap tussen foto's (accu); anders altijd aan
  float saturation = 1.5f, contrast = 1.2f, brightness = 1.0f, warmth = 0.0f;

  String hostname = "fotolijst";   // naam op het netwerk (DHCP en http://<naam>.local)
  String mqttHost;             // Home Assistant via MQTT ("" = uit)
  uint16_t mqttPort = 1883;
  String mqttUser, mqttPass;
  String webPass;              // wachtwoord voor de webpagina op het thuisnetwerk ("" = geen)
  String apPassword;           // wachtwoord van het eigen wifipunt, eenmalig gegenereerd

  bool complete() const { return wifiSsid.length() && immichUrl.length() && immichKey.length(); }
};

Settings loadSettings();
void saveSettings(const Settings &s);

// Keuzes die de webpagina en Home Assistant allebei aanbieden.
constexpr int REFRESH_N = 7;
extern const uint32_t REFRESH_OPTIONS[REFRESH_N];
extern const char *const REFRESH_LABELS[REFRESH_N];
String rotationName(int rotation);   // "Staand", "Liggend (180° gedraaid)", ...

// Geldige hostname: 1-32 tekens, a-z, 0-9 en '-', niet beginnend of eindigend met '-'.
bool validHostname(const String &h);

// Naam van het eigen wifipunt, bijv. "Fotolijst-3FA2" (laatste bytes van het MAC-adres).
String apName();
