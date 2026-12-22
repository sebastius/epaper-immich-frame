// Test van het rooster: tijdzone, rusttijd over middernacht, vaste tijden, zomertijd.
// Bouwen en draaien: test/host/build.sh
#include <cassert>
#include <cstdio>
#include <ctime>

#include "schedule.h"

static time_t fakeNow;
extern "C" time_t time(time_t *t) {   // de klok van de test
  if (t) *t = fakeNow;
  return fakeNow;
}

static time_t local(int y, int mo, int d, int h, int mi) {
  struct tm lt = {};
  lt.tm_year = y - 1900, lt.tm_mon = mo - 1, lt.tm_mday = d, lt.tm_hour = h, lt.tm_min = mi, lt.tm_isdst = -1;
  return mktime(&lt);
}

static int failures = 0;
static void expect(const char *what, time_t got, time_t want) {
  if (got != want) {
    char a[32], b[32];
    strftime(a, sizeof a, "%F %R %Z", localtime(&got));
    strftime(b, sizeof b, "%F %R %Z", localtime(&want));
    printf("FOUT %s: %s, verwacht %s\n", what, a, b);
    failures++;
  } else {
    printf("ok   %s\n", what);
  }
}

int main() {
  Settings s;
  schedule::begin(s);

  // Interval van een uur, geen rusttijd.
  s.refreshSeconds = 3600;
  fakeNow = local(2026, 12, 22, 14, 5);
  expect("interval", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 22, 15, 5));

  // Rusttijd 23:00-07:00: om 22:30 + 1 uur valt in de rust -> 07:00.
  s.quietOn = true;
  fakeNow = local(2026, 12, 22, 22, 30);
  expect("rusttijd over middernacht", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 23, 7, 0));
  fakeNow = local(2026, 12, 23, 3, 0);
  expect("opnieuw proberen in de rust", fakeNow + schedule::secondsUntilRetry(s), local(2026, 12, 23, 7, 0));
  assert(schedule::inQuietHours(s, local(2026, 12, 23, 6, 59)));
  assert(!schedule::inQuietHours(s, local(2026, 12, 23, 7, 0)));
  assert(schedule::inQuietHours(s, local(2026, 12, 22, 23, 0)));

  // Rusttijd overdag (12:00-14:00).
  s.quietFrom = 12 * 60, s.quietTo = 14 * 60;
  assert(schedule::inQuietHours(s, local(2026, 12, 22, 13, 0)));
  assert(!schedule::inQuietHours(s, local(2026, 12, 22, 23, 0)));
  s.quietFrom = 23 * 60, s.quietTo = 7 * 60;

  // Vaste tijden.
  s.scheduleMode = 1;
  s.fixedTimes = "07:00, 19:30";
  fakeNow = local(2026, 12, 22, 14, 5);
  expect("vaste tijd later vandaag", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 22, 19, 30));
  fakeNow = local(2026, 12, 22, 19, 30);   // net geweest: niet nog eens dezelfde minuut
  expect("vaste tijd morgen", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 23, 7, 0));
  s.fixedTimes = "03:00, 12:00";           // 03:00 valt in de rust: overslaan
  fakeNow = local(2026, 12, 22, 20, 0);
  expect("vaste tijd in de rust overgeslagen", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 23, 12, 0));
  s.fixedTimes = "03:00";                  // alleen in de rust: dan aan het eind ervan
  expect("alle tijden in de rust", fakeNow + schedule::secondsUntilNext(s), local(2026, 12, 23, 7, 0));

  // Zomertijd: in de nacht van 28 op 29 maart 2026 gaat de klok vooruit.
  s.quietOn = false;
  s.fixedTimes = "07:00";
  fakeNow = local(2026, 3, 28, 20, 0);
  const uint32_t secs = schedule::secondsUntilNext(s);
  expect("vaste tijd over de zomertijd heen", fakeNow + secs, local(2026, 3, 29, 7, 0));
  assert(secs == 10 * 3600);   // een uur korter dan normaal

  // Tijden lezen.
  int m[12], n;
  assert(schedule::parseTimes("7:05,19.30 ; 23:59", m, 12, n) && n == 3 && m[0] == 425 && m[1] == 1170 && m[2] == 1439);
  assert(schedule::parseTimes("", m, 12, n) && n == 0);
  assert(!schedule::parseTimes("24:00", m, 12, n));
  assert(!schedule::parseTimes("7", m, 12, n));
  assert(!schedule::parseTimes("07:5", m, 12, n));
  assert(schedule::minutesText(425) == String("07:05"));

  printf(failures ? "%d FOUTEN\n" : "alles goed\n", failures);
  return failures != 0;
}
