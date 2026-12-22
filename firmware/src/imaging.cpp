#include "imaging.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <initializer_list>

#include <JPEGDEC.h>

#include "red_jpeg.h"

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
static void *bigAlloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
#else
static void *bigAlloc(size_t n) { return malloc(n); }
#endif

namespace img {

constexpr int MAX_VIEW_W = 1600;   // breedste kijkbreedte (13.3" liggend)

// ------------------------------------------------------------------ JPEG

static JPEGDEC *decoder() {
  static JPEGDEC *d = nullptr;     // ~20 KB; eenmalig, liefst niet op de stack
  if (!d) d = new JPEGDEC();
  return d;
}

bool jpegSize(const uint8_t *data, size_t len, int &w, int &h) {
  JPEGDEC *j = decoder();
  if (!j->openRAM((uint8_t *)data, (int)len, nullptr)) return false;
  w = j->getWidth();
  h = j->getHeight();
  bool ok = j->getJPEGType() != JPEG_MODE_PROGRESSIVE;
  j->close();
  return ok;
}

// Afhankelijk van de interne route (C, SSE, ESP32-S3-SIMD) kan de decoder rood en blauw
// verwisselen. Per schaal wordt dat eenmalig bepaald met een rode test-JPEG.
static int8_t swapForScale[4] = {-1, -1, -1, -1};   // index: 0=1/1, 1=1/2, 2=1/4, 3=1/8
static bool curSwap = false;

static int probeCb(JPEGDRAW *d) {
  uint16_t p = d->pPixels[0];
  *(bool *)d->pUser = (p & 0x1F) > (p >> 11);   // blauwe bits groter dan rode: verwisseld
  return 0;
}

static int scaleIndex(int s) { return s == 8 ? 3 : s == 4 ? 2 : s == 2 ? 1 : 0; }
static int scaleOpt(int s) {
  return s == 8 ? JPEG_SCALE_EIGHTH : s == 4 ? JPEG_SCALE_QUARTER : s == 2 ? JPEG_SCALE_HALF : 0;
}

static bool isSwapped(int scale) {
  int8_t &v = swapForScale[scaleIndex(scale)];
  if (v < 0) {
    bool sw = false;
    JPEGDEC *j = decoder();
    if (j->openRAM((uint8_t *)RED_JPEG, sizeof(RED_JPEG), probeCb)) {
      j->setPixelType(RGB565_LITTLE_ENDIAN);
      j->setUserPointer(&sw);
      j->decode(0, 0, scaleOpt(scale));
      j->close();
    }
    v = sw;
  }
  return v;
}

static int drawCb(JPEGDRAW *d) {
  Image *im = (Image *)d->pUser;
  const int hMax = std::min(d->iHeight, im->h - d->y);
  const int wMax = std::min(d->iWidthUsed, im->w - d->x);
  for (int y = 0; y < hMax; y++) {
    const uint16_t *s = d->pPixels + y * d->iWidth;
    uint16_t *o = im->px + (size_t)(d->y + y) * im->w + d->x;
    if (!curSwap) {
      memcpy(o, s, wMax * 2);
    } else {
      for (int x = 0; x < wMax; x++) {
        uint16_t p = s[x];
        o[x] = (uint16_t)((p & 0x1F) << 11 | (p & 0x07E0) | (p >> 11));
      }
    }
  }
  return 1;
}

bool decodeJpeg(const uint8_t *data, size_t len, int minW, int minH, Image &out) {
  int w, h;
  if (!jpegSize(data, len, w, h)) return false;
  int scale = 1;
  for (int s : {8, 4, 2}) {
    if (w / s >= minW && h / s >= minH) {
      scale = s;
      break;
    }
  }
  curSwap = isSwapped(scale);
  JPEGDEC *j = decoder();
  if (!j->openRAM((uint8_t *)data, (int)len, drawCb)) return false;
  out.w = (w + scale - 1) / scale;
  out.h = (h + scale - 1) / scale;
  out.px = (uint16_t *)bigAlloc((size_t)out.w * out.h * 2);
  if (!out.px) {
    j->close();
    return false;
  }
  memset(out.px, 0xFF, (size_t)out.w * out.h * 2);
  j->setPixelType(RGB565_LITTLE_ENDIAN);
  j->setUserPointer(&out);
  bool ok = j->decode(0, 0, scaleOpt(scale)) == 1;
  j->close();
  if (!ok) freeImage(out);
  return ok;
}

void freeImage(Image &im) {
  free(im.px);
  im.px = nullptr;
  im.w = im.h = 0;
}

// ------------------------------------------------------------------ geometrie

void viewSize(const Target &t, int &w, int &h) {
  bool swap = t.rotation == 90 || t.rotation == 270;
  w = swap ? t.panelH : t.panelW;
  h = swap ? t.panelW : t.panelH;
}

void neededSize(const Target &t, Fit fit, int srcW, int srcH, int &minW, int &minH) {
  int vw, vh;
  viewSize(t, vw, vh);
  double target = (double)vw / vh, have = (double)srcW / srcH;
  bool widthBound = fit == Fit::Fill ? have < target : have > target;
  if (widthBound) {        // de breedte bepaalt de schaal
    minW = vw;
    minH = (int)(vw / have);
  } else {
    minH = vh;
    minW = (int)(vh * have);
  }
}

// Kijkpositie -> index op het paneel; false als hij buiten het paneel valt.
static inline bool toPanel(const Target &t, int x, int y, size_t &i) {
  int nx, ny;
  switch (t.rotation) {
    case 90: nx = t.panelW - 1 - y; ny = x; break;
    case 180: nx = t.panelW - 1 - x; ny = t.panelH - 1 - y; break;
    case 270: nx = y; ny = t.panelH - 1 - x; break;
    default: nx = x; ny = y;
  }
  if (nx < 0 || ny < 0 || nx >= t.panelW || ny >= t.panelH) return false;
  i = (size_t)ny * t.panelW + nx;
  return true;
}

void setPixel(const Target &t, uint8_t *frame, int x, int y, int idx) {
  size_t i;
  if (!toPanel(t, x, y, i)) return;
  uint8_t c = t.palette[idx].code;
  uint8_t &b = frame[i / 2];
  b = (i & 1) ? (uint8_t)((b & 0xF0) | c) : (uint8_t)((b & 0x0F) | (c << 4));
}

// ------------------------------------------------------------------ verwerking

static inline float clip(float v) { return v <= 0 ? 0 : v >= 255 ? 255 : (float)(int)(v + 0.5f); }

// Waar elke doelpixel zijn bronpixels vandaan haalt.
struct Mapping {
  int vw, vh;               // kijkbeeld
  int dx0, dy0, dw, dh;     // vlak in het kijkbeeld waar de foto komt (rest: wit)
  int16_t xs0[MAX_VIEW_W], xs1[MAX_VIEW_W];
  double sy0, fy;           // bronrij = sy0 + (y - dy0) * fy
};

static void buildMapping(const Image &src, int vw, int vh, Fit fit, float cx, float cy, Mapping &m) {
  m.vw = vw;
  m.vh = vh;
  double target = (double)vw / vh, have = (double)src.w / src.h;
  double sx0, sy0, sw = src.w, sh = src.h;
  if (fit == Fit::Fill) {
    // Grootste uitsnede met de verhouding van het kijkbeeld (zoals ImageOps.fit).
    if (have > target) sw = src.h * target;
    else sh = src.w / target;
    sx0 = (src.w - sw) * cx;
    sy0 = (src.h - sh) * cy;
    m.dx0 = m.dy0 = 0;
    m.dw = vw;
    m.dh = vh;
  } else {
    // Hele foto, gecentreerd, met witte randen.
    sx0 = sy0 = 0;
    if (have > target) {
      m.dw = vw;
      m.dh = std::max(1, (int)(vw / have + 0.5));
    } else {
      m.dh = vh;
      m.dw = std::max(1, (int)(vh * have + 0.5));
    }
    m.dx0 = (vw - m.dw) / 2;
    m.dy0 = (vh - m.dh) / 2;
  }
  double fx = sw / m.dw;
  m.fy = sh / m.dh;
  m.sy0 = sy0;
  for (int x = 0; x < m.dw && x < MAX_VIEW_W; x++) {
    int a = (int)(sx0 + x * fx), b = (int)(sx0 + (x + 1) * fx);
    if (b <= a) b = a + 1;
    if (a >= src.w) a = src.w - 1;
    if (b > src.w) b = src.w;
    m.xs0[x] = a;
    m.xs1[x] = b;
  }
}

// Gemiddelde over het bronvlak van doelpixel x op bronrijen [ya, yb), daarna verzadiging.
static inline void samplePixel(const Image &src, const Mapping &m, int x, int ya, int yb,
                               float sat, float out[3]) {
  uint32_t r = 0, g = 0, b = 0;
  const int xa = m.xs0[x], xb = m.xs1[x];
  for (int yy = ya; yy < yb; yy++) {
    const uint16_t *q = src.px + (size_t)yy * src.w + xa;
    for (int xx = xa; xx < xb; xx++, q++) {
      uint16_t p = *q;
      r += (p >> 11) & 0x1F;
      g += (p >> 5) & 0x3F;
      b += p & 0x1F;
    }
  }
  const float inv = 1.0f / (float)((yb - ya) * (xb - xa));   // enige deling per pixel
  float fr = clip(r * inv * (255.0f / 31)), fg = clip(g * inv * (255.0f / 63)),
        fb = clip(b * inv * (255.0f / 31));
  float l = fr * 0.299f + fg * 0.587f + fb * 0.114f;
  out[0] = clip(l + sat * (fr - l));
  out[1] = clip(l + sat * (fg - l));
  out[2] = clip(l + sat * (fb - l));
}

static inline void rowRange(const Image &src, const Mapping &m, int y, int &ya, int &yb) {
  ya = (int)(m.sy0 + (y - m.dy0) * m.fy);
  yb = (int)(m.sy0 + (y - m.dy0 + 1) * m.fy);
  if (yb <= ya) yb = ya + 1;
  if (ya >= src.h) ya = src.h - 1;
  if (yb > src.h) yb = src.h;
}

static inline int nearest(const Target &t, float r, float g, float b) {
  int best = 0;
  float bestD = 1e30f;
  for (int k = 0; k < t.paletteN; k++) {
    float dr = r - t.palette[k].r, dg = g - t.palette[k].g, db = b - t.palette[k].b;
    float d = dr * dr + dg * dg + db * db;
    if (d < bestD) { bestD = d; best = k; }
  }
  return best;
}

bool render(const Image &src, const Target &t, Fit fit, float cx, float cy, const Params &p,
            uint8_t *frame, uint8_t *preview) {
  if (!src.px) return false;
  int vw, vh;
  viewSize(t, vw, vh);
  if (vw > MAX_VIEW_W) return false;
  static Mapping m;   // ~6 KB: niet op de stack
  buildMapping(src, vw, vh, fit, cx, cy, m);

  // Gemiddelde helderheid (voor het contrast, zoals Pillow's ImageEnhance.Contrast) uit een
  // steekproef van 1 op 16 pixels: scheelt een volledige extra doorgang of een tussenbuffer.
  double lsum = 0;
  long n = 0;
  float c[3];
  for (int y = m.dy0; y < m.dy0 + m.dh; y += 4) {
    int ya, yb;
    rowRange(src, m, y, ya, yb);
    for (int x = 0; x < m.dw; x += 4) {
      samplePixel(src, m, x, ya, yb, p.saturation, c);
      lsum += c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
      n++;
    }
  }
  const float mean = n ? (float)(int)(lsum / n + 0.5) : 128;

  // Regel voor regel: kleurbewerking en Floyd-Steinberg tegen de paneelkleuren.
  static float errA[(MAX_VIEW_W + 2) * 3], errB[(MAX_VIEW_W + 2) * 3];
  float *errCur = errA, *errNext = errB;
  memset(errA, 0, sizeof errA);
  memset(errB, 0, sizeof errB);
  const float warmR = 1 + p.warmth, warmB = 1 - p.warmth / 2;
  for (int y = 0; y < vh; y++) {
    const bool inRows = y >= m.dy0 && y < m.dy0 + m.dh;
    int ya = 0, yb = 0;
    if (inRows) rowRange(src, m, y, ya, yb);
    for (int x = 0; x < vw; x++) {
      int best;
      const int sx = x - m.dx0;
      if (!inRows || sx < 0 || sx >= m.dw) {
        best = 1;   // wit (paletindex 1): rand bij passend maken
      } else {
        samplePixel(src, m, sx, ya, yb, p.saturation, c);
        for (int k = 0; k < 3; k++) c[k] = clip(clip(mean + p.contrast * (c[k] - mean)) * p.brightness);
        if (p.warmth != 0) {
          c[0] = std::min(255.0f, (float)(int)(c[0] * warmR));
          c[2] = (float)(int)(c[2] * warmB);
        }
        float *e = errCur + (x + 1) * 3;
        float r = clip(c[0] + e[0]), g = clip(c[1] + e[1]), b = clip(c[2] + e[2]);
        best = nearest(t, r, g, b);
        float er = r - t.palette[best].r, eg = g - t.palette[best].g, eb = b - t.palette[best].b;
        constexpr float F7 = 7 / 16.0f, F3 = 3 / 16.0f, F5 = 5 / 16.0f, F1 = 1 / 16.0f;
        float *right = e + 3, *dl = errNext + x * 3, *dn = dl + 3, *dr = dn + 3;
        right[0] += er * F7; right[1] += eg * F7; right[2] += eb * F7;
        dl[0] += er * F3;    dl[1] += eg * F3;    dl[2] += eb * F3;
        dn[0] += er * F5;    dn[1] += eg * F5;    dn[2] += eb * F5;
        dr[0] += er * F1;    dr[1] += eg * F1;    dr[2] += eb * F1;
      }
      setPixel(t, frame, x, y, best);
      if (preview) {
        uint8_t *o = preview + ((size_t)y * vw + x) * 3;
        o[0] = t.palette[best].r;
        o[1] = t.palette[best].g;
        o[2] = t.palette[best].b;
      }
    }
    std::swap(errCur, errNext);
    memset(errNext, 0, sizeof errA);
  }
  return true;
}

}  // namespace img
