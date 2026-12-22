// Kleuren per paneel: zoals ze er (ongeveer) echt uitzien, en de code die het paneel
// voor die kleur verwacht. Puur data, ook bruikbaar in de pc-test.
#pragma once
#include <stdint.h>

struct PaletteColor {
  uint8_t r, g, b;   // geschatte/gemeten werkelijke kleur op het paneel
  uint8_t code;      // 4-bit kleurcode voor het paneel
};

// Waveshare 5.65" ACeP (7 kleuren). Gemeten met een kalibratiefoto (2026-11-22),
// witgebalanceerd en uitgerekt tussen zwart en wit.
static const PaletteColor PALETTE_ACEP7[] = {
    {24, 25, 65, 0},     // zwart (blauwig)
    {235, 235, 235, 1},  // wit
    {44, 92, 61, 2},     // groen
    {19, 24, 92, 3},     // blauw
    {125, 25, 29, 4},    // rood
    {220, 186, 27, 5},   // geel
    {202, 131, 51, 6},   // oranje
};

// E Ink Spectra 6 (13.3" T133A01). Geschat, niet gemeten; naast elkaar met dezelfde foto
// op een telefoon goed genoeg bevonden (2026-12-22). Meten kan met tools/calibrate.py.
static const PaletteColor PALETTE_SPECTRA6[] = {
    {30, 30, 35, 0},     // zwart
    {230, 230, 225, 1},  // wit
    {230, 210, 40, 2},   // geel
    {170, 40, 35, 3},    // rood
    {40, 70, 150, 5},    // blauw
    {60, 110, 70, 6},    // groen
};
