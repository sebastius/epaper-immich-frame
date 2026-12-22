// Foto's ophalen uit Immich en omzetten naar een frame voor het scherm.
#pragma once
#include <Arduino.h>

#include "settings.h"

namespace photos {

struct Result {
  bool ok = false;
  uint32_t sleepSeconds = 300;   // tot de volgende poging
  String message;                // voor het log
  String id, name, date;         // de gekozen foto (Immich-id, bestandsnaam, opnamedatum)
  uint8_t *jpeg = nullptr;       // de gedownloade preview (PSRAM, vrijgeven met free()); ook bij ok
  size_t jpegLen = 0;
};

// Vult `frame` (FRAME_BYTES, zie board.h) met een nieuwe foto. `progress` (mag nullptr zijn)
// krijgt korte omschrijvingen van wat er gebeurt, voor de webinterface.
Result fetchFrame(const Settings &s, uint8_t *frame, void (*progress)(const char *) = nullptr);

}  // namespace photos
