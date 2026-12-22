// Tekstschermen op het e-paper: instructies om de fotolijst in te stellen, en meldingen.
#pragma once
#include <Arduino.h>

#include "imaging.h"

namespace screen {

struct SetupInfo {
  String reason;      // waarom dit scherm verschijnt, bijv. "Nog niet ingesteld"
  String apName;      // eigen wifipunt
  String apPassword;
  String lanUrl;      // adres op het thuisnetwerk, als de lijst daar al mee verbonden is
};

// Tekent het instructiescherm in `frame` (volledig, in paneelcodes).
void drawSetup(const img::Target &t, uint8_t *frame, const SetupInfo &info);

// Tekent een melding: titel, uitleg en (optioneel) het adres van de instellingen.
void drawMessage(const img::Target &t, uint8_t *frame, const String &title, const String &text,
                 const String &lanUrl);

// Over een foto heen: links onder een onderschrift, rechts onder een accumelding (elk mag leeg).
void drawOverlay(const img::Target &t, uint8_t *frame, const String &caption, const String &warning);

}  // namespace screen
