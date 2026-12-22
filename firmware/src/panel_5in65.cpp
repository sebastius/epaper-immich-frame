// Waveshare 5.65" ACeP via de bestaande driver in epd5in65f.cpp.
#include "board.h"
#if defined(PANEL_5IN65F)

#include "epd5in65f.h"
#include "log.h"
#include "panel.h"

namespace panel {

static const uint8_t *cur = nullptr;

static void fill(int y, uint8_t *row) { memcpy(row, cur + (size_t)y * (PANEL_W / 2), PANEL_W / 2); }

void begin() { epd::begin(); }

static void white(int, uint8_t *row) { memset(row, 0x11, PANEL_W / 2); }

bool clear() {
  if (!epd::init()) return false;
  bool ok = epd::show(white);
  epd::sleep();
  return ok;
}

bool show(const uint8_t *frame) {
  if (!epd::init()) return false;
  cur = frame;
  bool ok = epd::show(fill);
  epd::sleep();
  return ok;
}

}  // namespace panel

#endif  // PANEL_5IN65F
