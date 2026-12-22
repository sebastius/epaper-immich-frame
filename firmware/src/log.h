// Logging naar Serial: USB-CDC op de XIAO, de COM-poort op het oude S3-bordje.
#pragma once
#include <Arduino.h>

void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
