// Bord- en paneelkeuze. Precies één van de board-defines staat in platformio.ini.
#pragma once
#include <stdint.h>

#include "palettes.h"

#if defined(BOARD_XIAO_EE02)
// Seeed XIAO ePaper Display Board EE02 (XIAO ESP32-S3 Plus) + 13.3" Spectra 6 (T133A01).
// Pinnen volgens Seeed_GFX2 en het schema van de EE02 (V1.0).
#define PANEL_T133A01
constexpr int PANEL_W = 1200, PANEL_H = 1600;       // van zichzelf staand
constexpr int PIN_SCK = 7, PIN_MOSI = 9;
constexpr int PIN_CS = 44, PIN_CS2 = 41;            // master (linkerhelft) / slave (rechterhelft)
constexpr int PIN_DC = 10, PIN_RST = 38, PIN_BUSY = 4;
constexpr int PIN_PANEL_PWR = 43;                   // paneelvoeding, actief hoog
constexpr int PIN_BAT_ADC = 1, PIN_BAT_ADC_EN = 6;  // accuspanning via deler
constexpr int BUTTON_PINS[] = {2, 3, 5};            // actief laag, externe pull-up
// KEY1 = GPIO 2, KEY2 = GPIO 3, KEY3 = GPIO 5 (nagemeten op het bordje)
constexpr int BUTTON_NEW = 2, BUTTON_PREV = 3, BUTTON_SETUP = 5;   // nieuwe foto / vorige / instellen
constexpr bool HAS_BATTERY = true;
static const PaletteColor *const PALETTE = PALETTE_SPECTRA6;
constexpr int PALETTE_N = 6;
constexpr const char *BOARD_NAME = "XIAO EE02 + 13,3\" Spectra 6";

#elif defined(BOARD_S3_DEVKIT_5IN65)
// ESP32-S3 N16R8 devkit + Waveshare 5.65" ACeP (F).
#define PANEL_5IN65F
constexpr int PANEL_W = 600, PANEL_H = 448;         // van zichzelf liggend
constexpr int PIN_SCK = 12, PIN_MOSI = 11;
constexpr int PIN_CS = 10, PIN_CS2 = -1;
constexpr int PIN_DC = 9, PIN_RST = 8, PIN_BUSY = 7;
constexpr int PIN_PANEL_PWR = -1;
constexpr int PIN_BAT_ADC = -1, PIN_BAT_ADC_EN = -1;
constexpr int BUTTON_PINS[] = {-1};
constexpr int BUTTON_NEW = -1, BUTTON_PREV = -1, BUTTON_SETUP = -1;
constexpr bool HAS_BATTERY = false;
static const PaletteColor *const PALETTE = PALETTE_ACEP7;
constexpr int PALETTE_N = 7;
constexpr const char *BOARD_NAME = "ESP32-S3 + 5,65\" ACeP";

#else
#error "Kies een bord in platformio.ini (BOARD_XIAO_EE02 of BOARD_S3_DEVKIT_5IN65)"
#endif

constexpr uint32_t FRAME_BYTES = (uint32_t)PANEL_W * PANEL_H / 2;

// Index in PALETTE van wit en zwart (voor tekst en randen).
constexpr int PAL_BLACK = 0, PAL_WHITE = 1;
