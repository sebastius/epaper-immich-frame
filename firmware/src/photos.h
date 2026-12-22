// Foto's ophalen uit Immich en omzetten naar een frame voor het scherm.
#pragma once
#include <Arduino.h>

#include "imaging.h"
#include "settings.h"

namespace photos {

// Gegevens van een foto uit Immich.
struct Meta {
  String id, name;               // Immich-id, bestandsnaam
  String date;                   // opnamedatum "12-08-2023" (voor de webpagina)
  String taken;                  // opnamedatum "2023-08-12"
  String place;                  // plaats (of provincie/land), kan leeg zijn
  bool hasFaces = false;         // gezichten gevonden; dan het kader eromheen (0..1)
  float fx0 = 0, fy0 = 0, fx1 = 1, fy1 = 1;
};

struct Result {
  bool ok = false;
  String message;                // voor het log
  String warning;                // gelukt, maar iets om te melden (bijv. ontbrekend API-recht)
  Meta meta;
  uint8_t *jpeg = nullptr;       // de gedownloade preview (PSRAM, vrijgeven met free()); ook bij ok
  size_t jpegLen = 0;
};

// Vult `frame` (FRAME_BYTES, zie board.h) met een nieuwe foto. `progress` (mag nullptr zijn)
// krijgt korte omschrijvingen van wat er gebeurt, voor de webinterface.
Result fetchFrame(const Settings &s, uint8_t *frame, void (*progress)(const char *) = nullptr);

// De foto van vóór de huidige nog eens (herhaald: steeds verder terug, tot 30 foto's).
Result fetchPrevious(const Settings &s, uint8_t *frame, void (*progress)(const char *) = nullptr);

// Een al gedownloade foto opnieuw omzetten (na het wijzigen van beeldinstellingen).
// `meta` (mag nullptr zijn) voor bijsnijden op gezichten. `target` (mag nullptr zijn): ander
// doel dan het paneel, bijv. een kleiner voorbeeld voor de webpagina.
bool renderJpeg(const Settings &s, const uint8_t *jpeg, size_t len, const Meta *meta, uint8_t *frame,
                String &err, const img::Target *target = nullptr);

// Deze foto nooit meer tonen: onthouden, en bij bron "album" ook uit het album halen
// (Immich-recht albumAsset.delete). `message` zegt wat er gelukt is.
bool neverShow(const Settings &s, const String &id, String &message);

// Onderschrift: "Texel - 14 juli 2019" (mode 2), "14 juli 2019" (mode 1), "" (0).
String captionText(const Meta &m, int mode);

}  // namespace photos
