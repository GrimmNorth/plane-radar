#include "ui/radar_options.h"

#include <Arduino.h>
#include <Preferences.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "config.h"
#include "ui/radar_range.h"
#include <strings.h>

namespace ui::radar {

namespace {

constexpr char kPrefsNamespace[] = "radaropts";

Settings s_settings;
uint32_t s_generation = 0;
SemaphoreHandle_t s_mutex = nullptr;

void lock() {
  if (s_mutex == nullptr) s_mutex = xSemaphoreCreateMutex();
  xSemaphoreTake(s_mutex, portMAX_DELAY);
}
void unlock() { xSemaphoreGive(s_mutex); }

template <typename Fn>
void withPrefs(bool read_only, Fn fn) {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, read_only)) {
    return;
  }
  fn(prefs);
  prefs.end();
}

void readString(Preferences& p, const char* key, char* out, size_t len) {
  if (!p.isKey(key)) return;  // keep the default
  p.getString(key, out, len);
  out[len - 1] = '\0';
}

void sanitize(Settings& s) {
  if (s.facing > 3) s.facing = 0;
  if (s.plane_style > 1) s.plane_style = 0;
  if (s.max_alt_ft < 0 || s.max_alt_ft > 60000) s.max_alt_ft = 0;
  if (s.overhead_km > 10) s.overhead_km = 0;
  if (s.night_start > 23) s.night_start = 23;
  if (s.night_end > 23) s.night_end = 7;
  if (s.restart_hour > 23) s.restart_hour = 4;
  if (s.updates > 2) s.updates = 1;
  if (s.brightness < 5 || s.brightness > 100) s.brightness = 100;
  if (s.night_dim > 60) s.night_dim = 0;
  if (s.alt_unit > 1) s.alt_unit = 0;
  if (s.speed_unit > 2) s.speed_unit = 0;
  if (s.label_count > 20 && s.label_count != kNoLabels) s.label_count = 4;
  if (s.auto_info != 0 && (s.auto_info < 3 || s.auto_info > 60)) s.auto_info = 0;
  if (s.text_scale < 80 || s.text_scale > 130) s.text_scale = 100;
  if (s.scheme >= config::kSchemeCount) s.scheme = 0;
  if (s.shift_x < -kMaxShift || s.shift_x > kMaxShift) s.shift_x = 0;
  if (s.shift_y < -kMaxShift || s.shift_y > kMaxShift) s.shift_y = 0;
  if (s.rotate_deg < -kMaxRotate || s.rotate_deg > kMaxRotate) s.rotate_deg = 0;
  s.tz[sizeof(s.tz) - 1] = '\0';
  // A POSIX time zone only needs letters, digits and a few marks. Anything
  // else (quotes, angle brackets other than <>, spaces, pipes) is dropped so
  // the value can never break the settings page.
  {
    size_t j = 0;
    for (size_t i = 0; s.tz[i] != '\0'; ++i) {
      const char c = s.tz[i];
      const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                      (c >= 'a' && c <= 'z') || c == ',' || c == '.' ||
                      c == ':' || c == '/' || c == '+' || c == '-' ||
                      c == '<' || c == '>' || c == '_';
      if (ok) s.tz[j++] = c;
    }
    s.tz[j] = '\0';
  }
  s.watchlist[sizeof(s.watchlist) - 1] = '\0';
  if (s.tz[0] == '\0') strcpy(s.tz, "UTC0");
}

}  // namespace

float g_rot_cos = 1.0f;
float g_rot_sin = 0.0f;

namespace {
void updateRotation(int deg) {
  const float a = static_cast<float>(deg) * 0.01745329252f;
  g_rot_cos = cosf(a);
  g_rot_sin = deg == 0 ? 0.0f : sinf(a);
}
}  // namespace

void optionsInit() {
  Settings s;  // defaults
  withPrefs(true, [&s](Preferences& p) {
    // Keys from v2 keep their names so saved choices carry over.
    s.max_alt_ft = p.getInt("maxAlt", s.max_alt_ft);
    s.facing = p.getUChar("facing", s.facing);
    s.mil = p.getBool("mil", s.mil);
    s.mil_flash = p.getBool("milFlash", s.mil_flash);
    s.alert_pulse = p.getBool("alertPulse", s.alert_pulse);
    s.routes = p.getBool("routes", s.routes);

    s.alt_colours = p.getBool("altCol", s.alt_colours);
    s.trails = p.getBool("trails", s.trails);
    s.symbols = p.getBool("symbols", s.symbols);
    s.plane_style = p.getUChar("planeStyle", s.plane_style);
    s.focus = p.getBool("focus", s.focus);
    s.idle_clock = p.getBool("clock", s.idle_clock);
    s.emergency = p.getBool("emerg", s.emergency);
    s.overhead_km = p.getUChar("overKm", s.overhead_km);
    s.night = p.getBool("night", s.night);
    s.night_start = p.getUChar("nightOn", s.night_start);
    s.night_end = p.getUChar("nightOff", s.night_end);
    s.night_sun = p.getBool("nightSun", s.night_sun);
    readString(p, "tz", s.tz, sizeof(s.tz));
    s.idle_stats = p.getBool("idleStats", s.idle_stats);
    s.climb_arrows = p.getBool("climb", s.climb_arrows);
    s.sweep = p.getBool("sweep", s.sweep);
    s.track_lines = p.getBool("trackLine", s.track_lines);
    s.ring_labels = p.getBool("ringLbl", s.ring_labels);
    s.edge_dots = p.getBool("edgeDots", s.edge_dots);
    s.show_place = p.getBool("showPlace", s.show_place);
    s.scheme = p.getUChar("scheme", s.scheme);
    s.watch = p.getBool("watch", s.watch);
    readString(p, "watchlist", s.watchlist, sizeof(s.watchlist));
    s.messages = p.getBool("messages", s.messages);
    s.ota = p.getBool("ota", s.ota);
    s.backup_sources = p.getBool("backupSrc", s.backup_sources);
    s.nightly_restart = p.getBool("nightRst", s.nightly_restart);
    s.label_count = p.getUChar("labelN", s.label_count);
    s.auto_info = p.getUChar("autoInfo", s.auto_info);
    s.short_labels = p.getBool("shortLbl", s.short_labels);
    s.text_scale = p.getUChar("textPct", s.text_scale);
    s.shift_x = p.getChar("shiftX", s.shift_x);
    s.shift_y = p.getChar("shiftY", s.shift_y);
    s.rotate_deg = p.getChar("rotDeg", s.rotate_deg);
    s.medium_airports = p.getBool("midAp", s.medium_airports);
    s.restart_hour = p.getUChar("rstHour", s.restart_hour);
    s.updates = p.getUChar("updMode", s.updates);
    s.brightness = p.getUChar("bright", s.brightness);
    s.night_dim = p.getUChar("nightDim", s.night_dim);
    s.alt_unit = p.getUChar("altUnit", s.alt_unit);
    s.speed_unit = p.getUChar("spdUnit", s.speed_unit);
  });
  sanitize(s);
  lock();
  s_settings = s;
  updateRotation(s_settings.rotate_deg);
  ++s_generation;
  unlock();
  config::applyScheme(s.scheme);
}

const Settings& settings() { return s_settings; }

Settings settingsCopy() {
  lock();
  Settings copy = s_settings;
  unlock();
  return copy;
}

uint32_t settingsGeneration() { return s_generation; }

void saveSettings(const Settings& in) {
  Settings s = in;
  sanitize(s);
  lock();
  s_settings = s;
  updateRotation(s_settings.rotate_deg);
  ++s_generation;
  unlock();
  config::applyScheme(s.scheme);

  withPrefs(false, [&s](Preferences& p) {
    p.putInt("maxAlt", s.max_alt_ft);
    p.putUChar("facing", s.facing);
    p.putBool("mil", s.mil);
    p.putBool("milFlash", s.mil_flash);
    p.putBool("alertPulse", s.alert_pulse);
    p.putBool("routes", s.routes);
    p.putBool("altCol", s.alt_colours);
    p.putBool("trails", s.trails);
    p.putBool("symbols", s.symbols);
    p.putUChar("planeStyle", s.plane_style);
    p.putBool("focus", s.focus);
    p.putBool("clock", s.idle_clock);
    p.putBool("emerg", s.emergency);
    p.putUChar("overKm", s.overhead_km);
    p.putBool("night", s.night);
    p.putUChar("nightOn", s.night_start);
    p.putUChar("nightOff", s.night_end);
    p.putBool("nightSun", s.night_sun);
    p.putString("tz", s.tz);
    p.putBool("idleStats", s.idle_stats);
    p.putBool("climb", s.climb_arrows);
    p.putBool("sweep", s.sweep);
    p.putBool("trackLine", s.track_lines);
    p.putBool("ringLbl", s.ring_labels);
    p.putBool("edgeDots", s.edge_dots);
    p.putBool("showPlace", s.show_place);
    p.putUChar("scheme", s.scheme);
    p.putBool("watch", s.watch);
    p.putString("watchlist", s.watchlist);
    p.putBool("messages", s.messages);
    p.putBool("ota", s.ota);
    p.putBool("backupSrc", s.backup_sources);
    p.putBool("nightRst", s.nightly_restart);
    p.putUChar("labelN", s.label_count);
    p.putUChar("autoInfo", s.auto_info);
    p.putBool("shortLbl", s.short_labels);
    p.putUChar("textPct", s.text_scale);
    p.putChar("shiftX", s.shift_x);
    p.putChar("shiftY", s.shift_y);
    p.putChar("rotDeg", s.rotate_deg);
    p.putBool("midAp", s.medium_airports);
    p.putUChar("rstHour", s.restart_hour);
    p.putUChar("updMode", s.updates);
    p.putUChar("bright", s.brightness);
    p.putUChar("nightDim", s.night_dim);
    p.putUChar("altUnit", s.alt_unit);
    p.putUChar("spdUnit", s.speed_unit);
  });
  Serial.println("Settings saved");
}

void formatAltitude(bool on_ground, bool known, int32_t alt_ft, char* out,
                    size_t len) {
  if (len == 0) return;
  if (on_ground) {
    snprintf(out, len, "GND");
  } else if (!known) {
    out[0] = '\0';
  } else if (settings().alt_unit == 1) {
    snprintf(out, len, "%ld m", lroundf(static_cast<float>(alt_ft) * 0.3048f));
  } else {
    snprintf(out, len, "%ld ft", static_cast<long>(alt_ft));
  }
}

void formatSpeed(float knots, char* out, size_t len) {
  switch (settings().speed_unit) {
    case 1: snprintf(out, len, "%ld mph", lroundf(knots * 1.150779f)); break;
    case 2: snprintf(out, len, "%ld km/h", lroundf(knots * 1.852f)); break;
    default: snprintf(out, len, "%ld kt", lroundf(knots)); break;
  }
}

void formatDistance(float km, char* out, size_t len) {
  const bool miles = useMiles();
  const float d = miles ? km / 1.609344f : km;
  snprintf(out, len, d < 10.0f ? "%.1f %s" : "%.0f %s", d, miles ? "mi" : "km");
}

bool watchlistMatches(const char* type, const char* callsign, const char* reg,
                      const char* hex) {
  // Called from the fetch task while the settings page may be saving: copy
  // under the lock so we never read a half-written list.
  char list[sizeof(s_settings.watchlist)];
  lock();
  const bool on = s_settings.watch;
  strncpy(list, s_settings.watchlist, sizeof(list));
  unlock();
  if (!on) return false;
  list[sizeof(list) - 1] = '\0';
  char* save = nullptr;
  for (char* tok = strtok_r(list, ", ", &save); tok != nullptr;
       tok = strtok_r(nullptr, ", ", &save)) {
    const size_t n = strlen(tok);
    if (n == 0) continue;
    // Types, registrations and hex codes must match whole; callsigns by prefix
    // (so "RRR" catches every Red Arrows / RAF tanker flight).
    if (strcasecmp(tok, type) == 0 || strcasecmp(tok, reg) == 0 ||
        strcasecmp(tok, hex) == 0 || strncasecmp(tok, callsign, n) == 0) {
      return true;
    }
  }
  return false;
}

int scaledTextPx(int px) {
  return (px * settings().text_scale + 50) / 100;
}

void optionsReset() {
  lock();
  s_settings = Settings();
  updateRotation(s_settings.rotate_deg);
  ++s_generation;
  unlock();
  withPrefs(false, [](Preferences& p) { p.clear(); });
}

}  // namespace ui::radar
