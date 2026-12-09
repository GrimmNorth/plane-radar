#include "services/clock.h"

#include <Arduino.h>

#include <cstring>

#include "ui/radar_options.h"

namespace services::clock {

namespace {

bool s_started = false;
char s_applied_tz[sizeof(ui::radar::Settings::tz)] = "";

}  // namespace

void begin() {
  if (s_started) {
    return;
  }
  const ui::radar::Settings s = ui::radar::settingsCopy();
  configTzTime(s.tz, "pool.ntp.org", "time.google.com");
  strncpy(s_applied_tz, s.tz, sizeof(s_applied_tz) - 1);
  s_started = true;
}

void applyTimezone() {
  const ui::radar::Settings s = ui::radar::settingsCopy();
  if (strcmp(s.tz, s_applied_tz) == 0) {
    return;
  }
  strncpy(s_applied_tz, s.tz, sizeof(s_applied_tz) - 1);
  setenv("TZ", s.tz, 1);
  tzset();
  Serial.printf("Time zone: %s\n", s.tz);
}

bool localTime(struct tm* out) {
  const time_t now = time(nullptr);
  if (now < 1700000000) {  // not synced yet (clock still near 1970)
    return false;
  }
  localtime_r(&now, out);
  return true;
}

bool inNightWindow() {
  const ui::radar::Settings& s = ui::radar::settings();
  if (!s.night || s.night_start == s.night_end) {
    return false;
  }
  struct tm t;
  if (!localTime(&t)) {
    return false;
  }
  const int h = t.tm_hour;
  if (s.night_start < s.night_end) {
    return h >= s.night_start && h < s.night_end;  // e.g. 01:00-06:00
  }
  return h >= s.night_start || h < s.night_end;  // wraps midnight, e.g. 23-07
}

}  // namespace services::clock
