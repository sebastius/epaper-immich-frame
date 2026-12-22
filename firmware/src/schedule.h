// Tijd (NTP) en rooster: wanneer de volgende foto komt, met rusttijden en vaste tijden.
#pragma once
#include <Arduino.h>
#include <time.h>

#include "settings.h"

namespace schedule {

// Na het verbinden met wifi: tijdzone instellen en de klok via NTP laten gelijkzetten.
// De klok loopt ook door tijdens de diepe slaap.
void begin(const Settings &s);

bool timeValid();   // is de klok gezet?

// Seconden tot de volgende automatische foto. Zonder geldige klok: het interval.
uint32_t secondsUntilNext(const Settings &s);

// Seconden tot de volgende poging na een mislukte beurt (5 min, maar niet in de rusttijd).
uint32_t secondsUntilRetry(const Settings &s);

bool inQuietHours(const Settings &s, time_t t);

// "HH:MM"-lijst ("07:00, 19:30") naar minuten na middernacht; false bij een fout.
bool parseTimes(const String &text, int *minutes, int max, int &count);
String minutesText(int minutes);   // 420 -> "07:00"

// Voor de webpagina: "di 22-12 14:05" of "klok nog niet gezet".
String nowText();
String timeText(time_t t);

// Dagnummer (lokale tijd) voor "één keer per dag"-dingen; -1 zonder geldige klok.
long dayNumber();
int localHour();

}  // namespace schedule
