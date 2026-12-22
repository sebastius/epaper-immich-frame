// Logging en seriële opdrachten: USB-CDC op de XIAO; op het oude S3-devkit zowel de
// COM-poort als de native USB-poort.
#pragma once
#include <Arduino.h>

void logBegin();   // na Serial.begin()
void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Poort waarop een opdracht binnenkomt (NOW, IMG0), of nullptr.
Stream *commandPort();

// Wat er klaarstaat op die poort in één keer lezen (Stream::readBytes doet het per byte, en
// dat is voor de native USB te traag: wat niet op tijd gelezen wordt, raakt verloren).
size_t commandRead(Stream *port, uint8_t *buf, size_t n);
