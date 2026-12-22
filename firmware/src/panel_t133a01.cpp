// 13.3" E Ink Spectra 6 (T133A01, 1200x1600) op de Seeed XIAO EE02.
//
// Twee controllers: de master (CS) stuurt de linkerhelft van elke beeldregel aan, de slave
// (CS2) de rechterhelft. Algemene commando's gaan naar beide tegelijk (beide CS laag).
// Commandoreeks overgenomen uit Seeed_GFX2 (src/driver/epaper/Driver_T133A01.cpp), onder deze licentie:
//
// MIT License
//
// Copyright (c) 2026 Seeed Studio
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#include "board.h"
#if defined(PANEL_T133A01)

#include <SPI.h>

#include "log.h"
#include "panel.h"

namespace panel {

enum Target { MASTER, SLAVE, BOTH };

static SPISettings spiSettings(10000000, MSBFIRST, SPI_MODE0);

static void select(Target t) {
  digitalWrite(PIN_CS, t == SLAVE ? HIGH : LOW);
  digitalWrite(PIN_CS2, t == MASTER ? HIGH : LOW);
}

static void deselect() {
  digitalWrite(PIN_CS, HIGH);
  digitalWrite(PIN_CS2, HIGH);
}

static void command(Target t, uint8_t cmd, const uint8_t *data = nullptr, size_t len = 0) {
  SPI.beginTransaction(spiSettings);
  select(t);
  digitalWrite(PIN_DC, LOW);
  SPI.transfer(cmd);
  if (len) {
    digitalWrite(PIN_DC, HIGH);
    SPI.writeBytes(data, len);
  }
  deselect();
  SPI.endTransaction();
}

// BUSY: laag = bezig, hoog = klaar. Het paneel zet BUSY pas na een paar ms laag.
static bool waitReady(const char *what, uint32_t timeoutMs = 60000) {
  delay(10);
  uint32_t t0 = millis();
  while (digitalRead(PIN_BUSY) == LOW) {
    if (millis() - t0 > timeoutMs) {
      logf("  busy-timeout bij %s\n", what);
      return false;
    }
    delay(2);
  }
  logf("  %s: %lu ms\n", what, (unsigned long)(millis() - t0));
  return true;
}

void begin() {
  pinMode(PIN_CS, OUTPUT);
  pinMode(PIN_CS2, OUTPUT);
  pinMode(PIN_DC, OUTPUT);
  pinMode(PIN_RST, OUTPUT);
  pinMode(PIN_BUSY, INPUT);
  pinMode(PIN_PANEL_PWR, OUTPUT);
  digitalWrite(PIN_PANEL_PWR, LOW);
  deselect();
  digitalWrite(PIN_RST, HIGH);
  SPI.begin(PIN_SCK, -1, PIN_MOSI, -1);
}

static bool init() {
  digitalWrite(PIN_PANEL_PWR, HIGH);
  delay(50);
  digitalWrite(PIN_RST, LOW);
  delay(20);
  digitalWrite(PIN_RST, HIGH);
  delay(20);
  if (!waitReady("na reset", 5000)) return false;

  static const uint8_t r74[] = {0x00, 0x0C, 0x0C, 0xD9, 0xDD, 0xDD, 0x15, 0x15, 0x55};
  static const uint8_t rf0[] = {0x49, 0x55, 0x13, 0x5D, 0x05, 0x10};
  static const uint8_t psr[] = {0xDF, 0x69};
  static const uint8_t pll[] = {0x08};
  static const uint8_t dcdc[] = {0x44, 0x54, 0x00};
  static const uint8_t cdi[] = {0x37};
  static const uint8_t r60[] = {0x03, 0x03};
  static const uint8_t r86[] = {0x10};
  static const uint8_t pws[] = {0x22};
  static const uint8_t tres[] = {0x04, 0xB0, 0x03, 0x20};   // 1200 x 800 per controller
  static const uint8_t pwr[] = {0x0F, 0x00, 0x28, 0x2C, 0x28, 0x38};
  static const uint8_t rb6[] = {0x07};
  static const uint8_t btst[] = {0xE0, 0x20};
  static const uint8_t rb7[] = {0x01};
  static const uint8_t rb0[] = {0x01};
  static const uint8_t rb1[] = {0x02};

  command(MASTER, 0x74, r74, sizeof r74);
  command(BOTH, 0xF0, rf0, sizeof rf0);
  command(BOTH, 0x00, psr, sizeof psr);
  command(BOTH, 0x30, pll, sizeof pll);
  command(MASTER, 0xA5, dcdc, sizeof dcdc);
  command(BOTH, 0x50, cdi, sizeof cdi);
  command(BOTH, 0x60, r60, sizeof r60);
  command(BOTH, 0x86, r86, sizeof r86);
  command(BOTH, 0xE3, pws, sizeof pws);
  command(BOTH, 0x61, tres, sizeof tres);
  command(MASTER, 0x01, pwr, sizeof pwr);
  command(MASTER, 0xB6, rb6, sizeof rb6);
  command(MASTER, 0x06, btst, sizeof btst);
  command(MASTER, 0xB7, rb7, sizeof rb7);
  command(MASTER, 0x05, btst, sizeof btst);
  command(MASTER, 0xB0, rb0, sizeof rb0);
  command(MASTER, 0xB1, rb1, sizeof rb1);
  return true;
}

// frame == nullptr: alles wit.
static bool showFrame(const uint8_t *frame) {
  uint32_t t = millis();
  if (!init()) {
    digitalWrite(PIN_PANEL_PWR, LOW);
    return false;
  }
  static const uint8_t ccset[] = {0x01};
  command(BOTH, 0xE0, ccset, 1);
  waitReady("ccset", 5000);

  // Beeld: per controller de helft van elke regel (300 bytes = 600 pixels).
  const size_t rowBytes = PANEL_W / 2, half = rowBytes / 2;
  for (int chip = 0; chip < 2; chip++) {
    SPI.beginTransaction(spiSettings);
    select(chip == 0 ? MASTER : SLAVE);
    digitalWrite(PIN_DC, LOW);
    SPI.transfer(0x10);
    digitalWrite(PIN_DC, HIGH);
    static uint8_t white[PANEL_W / 4];
    memset(white, 0x11, sizeof white);
    for (int y = 0; y < PANEL_H; y++)
      SPI.writeBytes(frame ? frame + (size_t)y * rowBytes + chip * half : white, half);
    deselect();
    SPI.endTransaction();
  }

  static const uint8_t zero[] = {0x00};
  command(BOTH, 0x04);                       // power on
  bool ok = waitReady("power on");
  delay(30);
  command(BOTH, 0x12, zero, 1);              // verversen
  ok = waitReady("refresh") && ok;
  delay(30);
  command(BOTH, 0x02, zero, 1);              // power off
  waitReady("power off");
  delay(30);

  static const uint8_t sleepCode[] = {0xA5};
  command(MASTER, 0x07, sleepCode, 1);       // diepe slaap
  delay(10);
  digitalWrite(PIN_PANEL_PWR, LOW);
  logf("paneel ververst in %lu s\n", (unsigned long)((millis() - t) / 1000));
  return ok;
}

bool show(const uint8_t *frame) { return showFrame(frame); }
bool clear() { return showFrame(nullptr); }

}  // namespace panel

#endif  // PANEL_T133A01
