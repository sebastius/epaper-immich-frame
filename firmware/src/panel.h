// Gemeenschappelijke interface voor de e-paperpanelen (zie board.h voor de keuze).
#pragma once
#include <Arduino.h>

namespace panel {

// Pinnen en SPI klaarzetten. Eenmalig aanroepen.
void begin();

// Toont een volledig frame (PANEL_W x PANEL_H, 4 bit per pixel in paneelcodes, hoge nibble
// eerst) en zet het paneel daarna in diepe slaap. false bij een BUSY-timeout.
bool show(const uint8_t *frame);

// Maakt het hele scherm wit (een volledige verversing), tegen spookbeelden.
bool clear();

}  // namespace panel
