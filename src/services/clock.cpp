#include "services/clock.h"

#include <Arduino.h>

#include <cmath>
#include <cstring>

#include "services/radar_location.h"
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

bool sunTimesUtc(int* rise_min, int* set_min) {
  // NOAA approximation (good to a minute or two): sunrise and sunset at the
  // radar's location today, in minutes after midnight UTC. Recomputed daily.
  const time_t now = time(nullptr);
  if (now < 1700000000) return false;
  struct tm g;
  gmtime_r(&now, &g);
  static int cached_day = -1;
  static double cached_lat = 1000.0, cached_lon = 1000.0;
  static int rise = 0, set = 0;
  static bool valid = false;
  const double lat = location::lat();
  const double lon = location::lon();
  if (g.tm_yday != cached_day || lat != cached_lat || lon != cached_lon) {
    cached_day = g.tm_yday;
    cached_lat = lat;
    cached_lon = lon;
    const double pi = 3.14159265358979;
    const double gamma = 2.0 * pi / 365.0 * g.tm_yday;
    const double eqtime =
        229.18 * (0.000075 + 0.001868 * cos(gamma) - 0.032077 * sin(gamma) -
                  0.014615 * cos(2 * gamma) - 0.040849 * sin(2 * gamma));
    const double decl = 0.006918 - 0.399912 * cos(gamma) +
                        0.070257 * sin(gamma) - 0.006758 * cos(2 * gamma) +
                        0.000907 * sin(2 * gamma) - 0.002697 * cos(3 * gamma) +
                        0.00148 * sin(3 * gamma);
    const double lat_r = lat * pi / 180.0;
    const double cos_ha = cos(90.833 * pi / 180.0) / (cos(lat_r) * cos(decl)) -
                          tan(lat_r) * tan(decl);
    if (cos_ha > 1.0) {  // sun doesn't rise today
      rise = 1440;
      set = 0;
    } else if (cos_ha < -1.0) {  // sun doesn't set today
      rise = 0;
      set = 1440;
    } else {
      const double ha = acos(cos_ha) * 180.0 / pi;
      rise = static_cast<int>(lround(720.0 - 4.0 * (lon + ha) - eqtime));
      set = static_cast<int>(lround(720.0 - 4.0 * (lon - ha) - eqtime));
    }
    valid = true;
    Serial.printf("Sun: rise %02d:%02d, set %02d:%02d UTC\n",
                  ((rise % 1440) + 1440) % 1440 / 60, ((rise % 60) + 60) % 60,
                  ((set % 1440) + 1440) % 1440 / 60, ((set % 60) + 60) % 60);
  }
  *rise_min = rise;
  *set_min = set;
  return valid;
}

bool inNightWindow() {
  const ui::radar::Settings& s = ui::radar::settings();
  if (!s.night) {
    return false;
  }
  if (s.night_sun) {
    int rise = 0, set = 0;
    if (!sunTimesUtc(&rise, &set)) return false;
    const time_t now = time(nullptr);
    struct tm g;
    gmtime_r(&now, &g);
    // Minutes since midnight UTC, compared on a circle (sunrise/sunset can
    // fall either side of midnight UTC far from Greenwich).
    const int m = g.tm_hour * 60 + g.tm_min;
    const int day_len = ((set - rise) % 1440 + 1440) % 1440;
    if (rise == 1440 && set == 0) return true;   // polar night
    if (rise == 0 && set == 1440) return false;  // midnight sun
    const int since_rise = ((m - rise) % 1440 + 1440) % 1440;
    return since_rise >= day_len;  // after sunset, before sunrise
  }
  if (s.night_start == s.night_end) {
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
