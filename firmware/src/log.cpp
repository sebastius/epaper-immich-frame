#include "log.h"

#include <stdarg.h>

#include "board.h"

#if defined(BOARD_S3_DEVKIT_5IN65)
// Het devkit heeft twee USB-poorten: Serial is de COM-poort (USB-serieelchip); het log en
// de seriële opdrachten gaan óók over de native poort (USB-Serial-JTAG), die sneller is.
static HWCDC usb;
static bool usbOn = false;
#endif

void logBegin() {
#if defined(BOARD_S3_DEVKIT_5IN65)
  usb.setRxBufferSize(16384);
  usb.setTxTimeoutMs(0);   // geen pc aan de native poort: niet blijven wachten
  usb.setTimeout(500);
  usb.begin();
  usbOn = true;
#endif
}

Stream *commandPort() {
  if (Serial.available()) return &Serial;
#if defined(BOARD_S3_DEVKIT_5IN65)
  if (usbOn && usb.available()) return &usb;
#endif
  return nullptr;
}

void logf(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  Serial.print(buf);
#if defined(BOARD_S3_DEVKIT_5IN65)
  if (usbOn && usb) usb.print(buf);
#endif
}

size_t commandRead(Stream *port, uint8_t *buf, size_t n) {
#if defined(BOARD_S3_DEVKIT_5IN65)
  if (port == &usb) return usb.read(buf, n);
  return Serial.readBytes(buf, n);   // HardwareSerial: leest al in blokken
#else
  (void)port;
  return Serial.read(buf, n);   // XIAO: Serial is de native USB (HWCDC)
#endif
}
