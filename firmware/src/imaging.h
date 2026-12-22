// Beeldverwerking: JPEG -> frame in paneelkleuren (4 bit per pixel).
// Platformonafhankelijk (ook op de pc te bouwen voor tests); doet hetzelfde als
// tools/epaper.py.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "palettes.h"

namespace img {

// Gedecodeerde foto, RGB565 (2 bytes per pixel) om geheugen te sparen: een Immich-preview
// van 1440x1920 is zo 5,5 MB in plaats van 8,3 MB.
struct Image {
  int w = 0, h = 0;
  uint16_t *px = nullptr;
};

struct Params {
  float saturation = 1.5f;
  float contrast = 1.2f;
  float brightness = 1.0f;
  float warmth = 0.0f;
};

// Het paneel en hoe het hangt.
struct Target {
  int panelW, panelH;            // van zichzelf, zoals het frame in het geheugen staat
  int rotation;                  // 0, 90, 180, 270: hoe het beeld gedraaid op het paneel staat
  const PaletteColor *palette;   // index 0 = zwart, 1 = wit
  int paletteN;
};

// Afmetingen van het beeld zoals de kijker het ziet (na draaien).
void viewSize(const Target &t, int &w, int &h);

enum class Fit { Fill, Contain };   // bijsnijden tot vullend, of passend met witte randen

// Hoe groot een foto van srcW x srcH na decoderen minstens moet blijven om het kijkbeeld
// (Fill) of het passende vlak daarin (Contain) zonder vergroten te vullen.
void neededSize(const Target &t, Fit fit, int srcW, int srcH, int &minW, int &minH);

// Leest alleen de JPEG-header; false bij een onbruikbaar bestand (geen JPEG, progressief).
bool jpegSize(const uint8_t *data, size_t len, int &w, int &h);

// Decodeert een JPEG; de decoder verkleint zo veel mogelijk (1/2, 1/4, 1/8) zolang het
// resultaat minstens minW x minH blijft. `out.px` wordt gealloceerd (PSRAM op de ESP32);
// vrijgeven met freeImage().
bool decodeJpeg(const uint8_t *data, size_t len, int minW, int minH, Image &out);
void freeImage(Image &im);

// Zet de foto om naar het frame (panelW*panelH/2 bytes): bijsnijden of passend maken,
// verkleinen, kleurbewerking, dithering, draaien. centerX/centerY (0..1): waar bijgesneden
// wordt, in kijkrichting. `preview` (optioneel, kijkbreedte*kijkhoogte*3 bytes) krijgt het
// resultaat in paneelkleuren, in kijkrichting.
bool render(const Image &src, const Target &t, Fit fit, float centerX, float centerY,
            const Params &p, uint8_t *frame, uint8_t *preview = nullptr);

// Zet één pixel (kijkcoördinaten) in het frame, met paletindex.
void setPixel(const Target &t, uint8_t *frame, int x, int y, int paletteIndex);

}  // namespace img
