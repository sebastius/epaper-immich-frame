// Instellingen, bewaard in flash (NVS). In te stellen via de webinterface.
#pragma once
#include <Arduino.h>

struct Settings {
  String wifiSsid, wifiPass;
  String immichUrl, immichKey, immichAlbum = "Fotolijst";   // album: ook meerdere, met komma's
  uint8_t source = 0;          // 0 = album(s), 1 = favorieten, 2 = personen, 3 = op deze dag
  String people;               // bij bron "personen": namen, met komma's

  uint32_t refreshSeconds = 3600;
  int rotation = 0;            // 0/90/180/270: hoe het beeld op het paneel gedraaid staat
  bool onlyMatching = true;    // liefst foto's in dezelfde stand als het lijstje
  bool contain = false;        // hele foto met witte randen i.p.v. bijsnijden
  bool lowPower = false;       // diepe slaap tussen foto's (accu); anders altijd aan
  float saturation = 1.5f, contrast = 1.2f, brightness = 1.0f, warmth = 0.0f;
  bool faces = true;           // bij bijsnijden de gezichten in beeld houden (Immich: face.read)
  uint8_t caption = 0;         // onderschrift: 0 = geen, 1 = datum, 2 = datum en plaats

  // Rooster
  String timezone = "CET-1CEST,M3.5.0,M10.5.0/3";   // POSIX-tijdzone (standaard: Nederland)
  uint8_t scheduleMode = 0;    // 0 = elk interval (refreshSeconds), 1 = op vaste tijden
  String fixedTimes = "07:00";
  bool quietOn = false;        // rusttijd: dan niet verversen
  uint16_t quietFrom = 23 * 60, quietTo = 7 * 60;   // minuten na middernacht
  bool hold = false;           // foto vasthouden: niet automatisch wisselen

  // Onderhoud
  bool cleanDaily = false;     // één keer per dag eerst wit verversen (tegen spookbeelden)
  bool lowBatWarn = true;      // melding op het scherm bij een bijna lege accu
  uint8_t otaMode = 1;         // updates via GitHub: 0 = niet zoeken, 1 = melden, 2 = zelf installeren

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
constexpr int SOURCE_N = 4;
extern const char *const SOURCE_LABELS[SOURCE_N];
constexpr int CAPTION_N = 3;
extern const char *const CAPTION_LABELS[CAPTION_N];
constexpr int OTA_N = 3;
extern const char *const OTA_LABELS[OTA_N];
constexpr int REFRESH_N = 7;
extern const uint32_t REFRESH_OPTIONS[REFRESH_N];
extern const char *const REFRESH_LABELS[REFRESH_N];
String rotationName(int rotation);   // "Staand", "Liggend (180° gedraaid)", ...

// Geldige hostname: 1-32 tekens, a-z, 0-9 en '-', niet beginnend of eindigend met '-'.
bool validHostname(const String &h);

// Naam van het eigen wifipunt, bijv. "Fotolijst-3FA2" (laatste bytes van het MAC-adres).
String apName();
