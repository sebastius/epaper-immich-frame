#include "screen.h"

#include <Adafruit_GFX.h>
#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans18pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <Fonts/FreeSansBold12pt7b.h>
#include <Fonts/FreeSansBold18pt7b.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <qrcode.h>

namespace screen {

// Adafruit-GFX-tekenvlak dat rechtstreeks in het paneelframe schrijft (kleur = paletindex).
class FrameGfx : public Adafruit_GFX {
 public:
  FrameGfx(const img::Target &t, uint8_t *frame, int w, int h)
      : Adafruit_GFX(w, h), t_(t), frame_(frame) {}
  void drawPixel(int16_t x, int16_t y, uint16_t c) override {
    if (x < 0 || y < 0 || x >= _width || y >= _height) return;
    img::setPixel(t_, frame_, x, y, c);
  }

 private:
  const img::Target &t_;
  uint8_t *frame_;
};

// Paletindex die het meest op een kleur lijkt (voor accenten: rood, blauw).
static int closest(const img::Target &t, int r, int g, int b) {
  int best = 0;
  long bestD = LONG_MAX;
  for (int i = 0; i < t.paletteN; i++) {
    long dr = r - t.palette[i].r, dg = g - t.palette[i].g, db = b - t.palette[i].b;
    long d = dr * dr + dg * dg + db * db;
    if (d < bestD) { bestD = d; best = i; }
  }
  return best;
}

struct Fonts {
  const GFXfont *title, *big, *body, *small;
  int margin, gap, qrModule;
};

static Fonts fontsFor(int w, int h) {
  if (min(w, h) >= 900)   // 13.3"
    return {&FreeSansBold24pt7b, &FreeSansBold18pt7b, &FreeSans18pt7b, &FreeSans12pt7b, 70, 26, 9};
  return {&FreeSansBold12pt7b, &FreeSansBold12pt7b, &FreeSans9pt7b, &FreeSans9pt7b, 16, 8, 3};
}

// Schrijft tekst met woordafbreking binnen maxW; geeft de nieuwe y (onder de tekst) terug.
static int textBlock(FrameGfx &g, const String &text, int x, int y, int maxW, const GFXfont *font,
                     int color) {
  g.setFont(font);
  g.setTextColor(color);
  const int lineH = font->yAdvance;
  String line;
  int pos = 0;
  y += lineH * 3 / 4;   // basislijn
  auto flush = [&](const String &l) {
    g.setCursor(x, y);
    g.print(l);
    y += lineH;
  };
  while (pos <= (int)text.length()) {
    int sp = text.indexOf(' ', pos);
    if (sp < 0) sp = text.length();
    String word = text.substring(pos, sp);
    String trial = line.length() ? line + " " + word : word;
    int16_t bx, by;
    uint16_t bw, bh;
    g.getTextBounds(trial, 0, 0, &bx, &by, &bw, &bh);
    if ((int)bw > maxW && line.length()) {
      flush(line);
      line = word;
    } else {
      line = trial;
    }
    pos = sp + 1;
  }
  if (line.length()) flush(line);
  return y - lineH * 3 / 4;
}

static int qrSize = 0;
static uint8_t qrBits[177 * 177 / 8 + 1];

static void qrCopy(esp_qrcode_handle_t q) {
  qrSize = esp_qrcode_get_size(q);
  memset(qrBits, 0, sizeof qrBits);
  for (int y = 0; y < qrSize; y++)
    for (int x = 0; x < qrSize; x++)
      if (esp_qrcode_get_module(q, x, y)) qrBits[(y * qrSize + x) / 8] |= 1 << ((y * qrSize + x) % 8);
}

// Tekent een QR-code met linksboven (x, y); geeft de breedte terug.
static int drawQr(FrameGfx &g, const String &text, int x, int y, int module) {
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = qrCopy;
  cfg.max_qrcode_version = 10;
  cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
  qrSize = 0;
  if (esp_qrcode_generate(&cfg, text.c_str()) != ESP_OK || !qrSize) return 0;
  const int quiet = 2;   // witte rand
  int total = (qrSize + 2 * quiet) * module;
  g.fillRect(x, y, total, total, 1 /* wit */);
  for (int yy = 0; yy < qrSize; yy++)
    for (int xx = 0; xx < qrSize; xx++)
      if (qrBits[(yy * qrSize + xx) / 8] & (1 << ((yy * qrSize + xx) % 8)))
        g.fillRect(x + (xx + quiet) * module, y + (yy + quiet) * module, module, module, 0);
  return total;
}

// Tekst die in een QR-code voor wifi staat (zie de "WIFI:"-notatie); ;,:\" ontsnappen.
static String wifiQr(const String &ssid, const String &pass) {
  auto esc = [](const String &s) {
    String o;
    for (char c : s) {
      if (c == '\\' || c == ';' || c == ',' || c == ':' || c == '"') o += '\\';
      o += c;
    }
    return o;
  };
  return "WIFI:T:WPA;S:" + esc(ssid) + ";P:" + esc(pass) + ";;";
}

void drawSetup(const img::Target &t, uint8_t *frame, const SetupInfo &info) {
  int w, h;
  img::viewSize(t, w, h);
  FrameGfx g(t, frame, w, h);
  g.fillScreen(1 /* wit */);
  const Fonts f = fontsFor(w, h);
  const int red = closest(t, 200, 30, 30), blue = closest(t, 30, 60, 160);
  const int x = f.margin, maxW = w - 2 * f.margin;
  int y = f.margin;

  y = textBlock(g, "Fotolijst instellen", x, y, maxW, f.title, 0) + f.gap / 2;
  if (info.reason.length()) y = textBlock(g, info.reason, x, y, maxW, f.body, red);
  y += f.gap;

  y = textBlock(g, "1. Verbind met het wifi-netwerk", x, y, maxW, f.body, 0);
  y = textBlock(g, info.apName, x + f.margin / 2, y, maxW, f.big, blue);
  y = textBlock(g, "wachtwoord: " + info.apPassword, x + f.margin / 2, y, maxW, f.big, blue) + f.gap;

  y = textBlock(g, "2. Open in je browser", x, y, maxW, f.body, 0);
  y = textBlock(g, "http://192.168.4.1", x + f.margin / 2, y, maxW, f.big, blue) + f.gap;

  // Twee QR-codes naast elkaar (of onder elkaar als het niet past).
  int qx = x, qy = y;
  int q1 = drawQr(g, wifiQr(info.apName, info.apPassword), qx, qy, f.qrModule);
  int capY = qy + q1;
  int q2x = qx + q1 + f.margin;
  int q2 = 0;
  if (q2x + q1 <= w - f.margin) {
    q2 = drawQr(g, "http://192.168.4.1", q2x, qy, f.qrModule);
  }
  textBlock(g, "wifi", qx + f.qrModule * 2, capY, q1, f.small, 0);
  if (q2) textBlock(g, "website", q2x + f.qrModule * 2, capY, q2, f.small, 0);
  y = capY + f.small->yAdvance + f.gap;

  y = textBlock(g, "3. Vul je wifi, het Immich-adres en de API-sleutel in, en kies Opslaan.", x, y,
                maxW, f.body, 0) + f.gap;
  if (info.lanUrl.length())
    textBlock(g, "Of op je eigen wifi: " + info.lanUrl, x, y, maxW, f.small, 0);
}

void drawMessage(const img::Target &t, uint8_t *frame, const String &title, const String &text,
                 const String &lanUrl) {
  int w, h;
  img::viewSize(t, w, h);
  FrameGfx g(t, frame, w, h);
  g.fillScreen(1 /* wit */);
  const Fonts f = fontsFor(w, h);
  const int red = closest(t, 200, 30, 30), blue = closest(t, 30, 60, 160);
  const int x = f.margin, maxW = w - 2 * f.margin;
  int y = f.margin;
  y = textBlock(g, title, x, y, maxW, f.title, red) + f.gap;
  y = textBlock(g, text, x, y, maxW, f.body, 0) + f.gap;
  if (lanUrl.length()) {
    y = textBlock(g, "Instellingen:", x, y, maxW, f.body, 0);
    y = textBlock(g, lanUrl, x + f.margin / 2, y, maxW, f.big, blue) + f.gap;
    drawQr(g, lanUrl, x, y, f.qrModule);
  }
}

// De lettertypes hebben alleen ASCII: "Zürich" -> "Zurich", "°" eruit.
static String ascii(const String &in) {
  static const char *const from[] = {"á", "à", "â", "ä", "ã", "å", "é", "è", "ê", "ë", "í", "ì", "î", "ï", "ó",
                                     "ò", "ô", "ö", "õ", "ø", "ú", "ù", "û", "ü", "ç", "ñ", "ß", "Á", "À", "Ä",
                                     "É", "È", "Ö", "Ü", "Ø", "Å", "æ", "Æ", "ł", "š", "ž", "č", "ř"};
  static const char *const to[] = {"a", "a", "a", "a", "a", "a", "e", "e", "e", "e", "i", "i", "i", "i", "o",
                                   "o", "o", "o", "o", "o", "u", "u", "u", "u", "c", "n", "ss", "A", "A", "A",
                                   "E", "E", "O", "U", "O", "A", "ae", "AE", "l", "s", "z", "c", "r"};
  String s = in;
  for (size_t i = 0; i < sizeof from / sizeof from[0]; i++) s.replace(from[i], to[i]);
  String o;
  for (char c : s)
    if ((unsigned char)c >= 32 && (unsigned char)c < 127) o += c;
  return o;
}

// Tekst in een wit vlakje; alignRight: tegen de rechterkant.
static void label(FrameGfx &g, const String &text, int edgeX, int baseY, bool alignRight, const GFXfont *font,
                  int color, int pad) {
  g.setFont(font);
  int16_t bx, by;
  uint16_t bw, bh;
  g.getTextBounds(text, 0, 0, &bx, &by, &bw, &bh);
  const int boxW = bw + 2 * pad, boxH = font->yAdvance + pad;
  const int x = alignRight ? edgeX - boxW : edgeX;
  const int y = baseY - boxH;
  g.fillRoundRect(x, y, boxW, boxH, pad, 1 /* wit */);
  g.setTextColor(color);
  g.setCursor(x + pad - bx, y + pad / 2 + font->yAdvance * 3 / 4);
  g.print(text);
}

void drawOverlay(const img::Target &t, uint8_t *frame, const String &caption, const String &warning) {
  if (caption.isEmpty() && warning.isEmpty()) return;
  int w, h;
  img::viewSize(t, w, h);
  FrameGfx g(t, frame, w, h);
  const bool big = min(w, h) >= 900;
  const GFXfont *font = big ? &FreeSans18pt7b : &FreeSans9pt7b;
  const int margin = big ? 24 : 8, pad = big ? 14 : 6;
  if (caption.length()) label(g, ascii(caption), margin, h - margin, false, font, 0, pad);
  if (warning.length()) label(g, ascii(warning), w - margin, h - margin, true, font, closest(t, 200, 30, 30), pad);
}

}  // namespace screen
