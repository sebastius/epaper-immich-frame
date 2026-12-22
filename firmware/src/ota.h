// Firmware bijwerken: via GitHub Releases, of met een .bin die je op de webpagina uploadt.
#pragma once
#include <Arduino.h>

namespace ota {

// Naam van het bestand bij een release voor dit bordje, bijv. "firmware-ee02_13in3.bin".
String assetName();

struct Release {
  String version;   // "1.2.0" (zonder "v")
  String page;      // webpagina van de release
  String binUrl;    // het .bin-bestand voor dit bordje ("" = niet bij deze release)
};

// Vraagt de nieuwste release op bij GitHub (enkele seconden). false + err bij een fout.
bool latest(Release &r, String &err);

// Is versie a nieuwer dan b? ("1.10.0" > "1.9.2")
bool newer(const String &a, const String &b);

// Downloadt en installeert; start bij succes opnieuw op (komt dan niet terug).
// `progress` krijgt het percentage.
bool install(const String &url, String &err, void (*progress)(int percent));

}  // namespace ota
