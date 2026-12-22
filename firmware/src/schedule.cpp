#include "schedule.h"


namespace schedule {

static constexpr uint32_t RETRY_SECONDS = 300;

void begin(const Settings &s) {
  configTzTime(s.timezone.c_str(), "pool.ntp.org", "time.google.com");
}

bool timeValid() { return time(nullptr) > 1700000000; }

static int minuteOfDay(time_t t) {
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour * 60 + lt.tm_min;
}

bool inQuietHours(const Settings &s, time_t t) {
  if (!s.quietOn || s.quietFrom == s.quietTo) return false;
  const int m = minuteOfDay(t);
  return s.quietFrom < s.quietTo ? (m >= s.quietFrom && m < s.quietTo)
                                 : (m >= s.quietFrom || m < s.quietTo);   // over middernacht
}

// Eerste moment na t dat de lokale klok op minuut `target` staat (seconde 0).
static time_t nextAtMinute(time_t t, int target) {
  struct tm lt;
  localtime_r(&t, &lt);
  lt.tm_hour = target / 60;
  lt.tm_min = target % 60;
  lt.tm_sec = 0;
  lt.tm_isdst = -1;
  time_t c = mktime(&lt);
  while (c <= t) {
    lt.tm_mday++;   // mktime normaliseert, ook over zomer-/wintertijd
    lt.tm_isdst = -1;
    c = mktime(&lt);
  }
  return c;
}

// Als t in de rusttijd valt: het einde ervan, anders t.
static time_t afterQuiet(const Settings &s, time_t t) {
  return inQuietHours(s, t) ? nextAtMinute(t, s.quietTo) : t;
}

static uint32_t until(time_t t) {
  const time_t now = time(nullptr);
  return t > now ? (uint32_t)(t - now) : 1;
}

uint32_t secondsUntilNext(const Settings &s) {
  if (!timeValid()) return s.refreshSeconds;
  const time_t now = time(nullptr);
  if (s.scheduleMode == 1) {
    int times[12], n = 0;
    if (parseTimes(s.fixedTimes, times, 12, n) && n > 0) {
      time_t best = 0;
      for (int i = 0; i < n; i++) {
        time_t c = nextAtMinute(now + 30, times[i]);   // niet nog eens dezelfde minuut
        if (inQuietHours(s, c)) continue;
        if (!best || c < best) best = c;
      }
      if (best) return until(best);
      // Alle tijden in de rusttijd: dan aan het eind ervan.
      return until(nextAtMinute(now, s.quietTo));
    }
  }
  return until(afterQuiet(s, now + s.refreshSeconds));
}

uint32_t secondsUntilRetry(const Settings &s) {
  if (!timeValid()) return RETRY_SECONDS;
  return until(afterQuiet(s, time(nullptr) + RETRY_SECONDS));
}

bool parseTimes(const String &text, int *minutes, int max, int &count) {
  count = 0;
  int i = 0;
  const int len = text.length();
  while (i < len) {
    while (i < len && (text[i] == ' ' || text[i] == ',' || text[i] == ';')) i++;
    if (i >= len) break;
    int h = 0, m = 0, digits = 0;
    while (i < len && isdigit((unsigned char)text[i])) h = h * 10 + (text[i++] - '0'), digits++;
    if (!digits || digits > 2 || i >= len || (text[i] != ':' && text[i] != '.')) return false;
    i++;
    digits = 0;
    while (i < len && isdigit((unsigned char)text[i])) m = m * 10 + (text[i++] - '0'), digits++;
    if (digits != 2 || h > 23 || m > 59 || count >= max) return false;
    minutes[count++] = h * 60 + m;
  }
  return true;
}

String minutesText(int minutes) {
  char b[8];
  snprintf(b, sizeof b, "%02d:%02d", (minutes / 60) % 24, minutes % 60);
  return b;
}

String timeText(time_t t) {
  static const char *days[] = {"zo", "ma", "di", "wo", "do", "vr", "za"};
  struct tm lt;
  localtime_r(&t, &lt);
  char b[24];
  snprintf(b, sizeof b, "%s %02d-%02d %02d:%02d", days[lt.tm_wday], lt.tm_mday, lt.tm_mon + 1, lt.tm_hour,
           lt.tm_min);
  return b;
}

String nowText() { return timeValid() ? timeText(time(nullptr)) : String("klok nog niet gezet"); }

long dayNumber() {
  if (!timeValid()) return -1;
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  return (lt.tm_year + 1900L) * 400 + lt.tm_yday;
}

int localHour() {
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  return lt.tm_hour;
}

}  // namespace schedule
