// Minimale Arduino-vervanger om schedule.cpp op de pc te testen.
#pragma once
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

class String {
 public:
  String() = default;
  String(const char *s) : s_(s ? s : "") {}
  String(const std::string &s) : s_(s) {}
  unsigned length() const { return s_.size(); }
  char operator[](unsigned i) const { return i < s_.size() ? s_[i] : 0; }
  const char *c_str() const { return s_.c_str(); }
  bool isEmpty() const { return s_.empty(); }
  bool operator==(const String &o) const { return s_ == o.s_; }
  String operator+(const String &o) const { return String(s_ + o.s_); }

 private:
  std::string s_;
};

inline void configTzTime(const char *tz, const char *, const char * = nullptr, const char * = nullptr) {
  setenv("TZ", tz, 1);
  tzset();
}
