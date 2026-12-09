#include "ui/radar_options.h"

#include <Arduino.h>
#include <Preferences.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstring>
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
  if (s.max_alt_ft < 0 || s.max_alt_ft > 60000) s.max_alt_ft = 0;
  if (s.overhead_km > 10) s.overhead_km = 0;
  if (s.night_start > 23) s.night_start = 23;
  if (s.night_end > 23) s.night_end = 7;
  if (s.restart_hour > 23) s.restart_hour = 4;
  if (s.label_count > 20) s.label_count = 4;
  if (s.mqtt_port == 0) s.mqtt_port = 1883;
  s.tz[sizeof(s.tz) - 1] = '\0';
  s.mqtt_host[sizeof(s.mqtt_host) - 1] = '\0';
  s.mqtt_user[sizeof(s.mqtt_user) - 1] = '\0';
  s.mqtt_pass[sizeof(s.mqtt_pass) - 1] = '\0';
  s.watchlist[sizeof(s.watchlist) - 1] = '\0';
  if (s.tz[0] == '\0') strcpy(s.tz, "UTC0");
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
    s.routes = p.getBool("routes", s.routes);

    s.alt_colours = p.getBool("altCol", s.alt_colours);
    s.trails = p.getBool("trails", s.trails);
    s.symbols = p.getBool("symbols", s.symbols);
    s.focus = p.getBool("focus", s.focus);
    s.idle_clock = p.getBool("clock", s.idle_clock);
    s.emergency = p.getBool("emerg", s.emergency);
    s.overhead_km = p.getUChar("overKm", s.overhead_km);
    s.night = p.getBool("night", s.night);
    s.night_start = p.getUChar("nightOn", s.night_start);
    s.night_end = p.getUChar("nightOff", s.night_end);
    readString(p, "tz", s.tz, sizeof(s.tz));
    s.mqtt = p.getBool("mqtt", s.mqtt);
    readString(p, "mqHost", s.mqtt_host, sizeof(s.mqtt_host));
    s.mqtt_port = p.getUShort("mqPort", s.mqtt_port);
    readString(p, "mqUser", s.mqtt_user, sizeof(s.mqtt_user));
    readString(p, "mqPass", s.mqtt_pass, sizeof(s.mqtt_pass));
    s.weather = p.getBool("weather", s.weather);
    s.idle_stats = p.getBool("idleStats", s.idle_stats);
    s.climb_arrows = p.getBool("climb", s.climb_arrows);
    s.sweep = p.getBool("sweep", s.sweep);
    s.detail_card = p.getBool("detail", s.detail_card);
    s.watch = p.getBool("watch", s.watch);
    readString(p, "watchlist", s.watchlist, sizeof(s.watchlist));
    s.mqtt_control = p.getBool("mqCtl", s.mqtt_control);
    s.messages = p.getBool("messages", s.messages);
    s.ota = p.getBool("ota", s.ota);
    s.backup_sources = p.getBool("backupSrc", s.backup_sources);
    s.nightly_restart = p.getBool("nightRst", s.nightly_restart);
    s.label_count = p.getUChar("labelN", s.label_count);
    s.short_labels = p.getBool("shortLbl", s.short_labels);
    s.restart_hour = p.getUChar("rstHour", s.restart_hour);
  });
  sanitize(s);
  lock();
  s_settings = s;
  ++s_generation;
  unlock();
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
  ++s_generation;
  unlock();

  withPrefs(false, [&s](Preferences& p) {
    p.putInt("maxAlt", s.max_alt_ft);
    p.putUChar("facing", s.facing);
    p.putBool("mil", s.mil);
    p.putBool("milFlash", s.mil_flash);
    p.putBool("routes", s.routes);
    p.putBool("altCol", s.alt_colours);
    p.putBool("trails", s.trails);
    p.putBool("symbols", s.symbols);
    p.putBool("focus", s.focus);
    p.putBool("clock", s.idle_clock);
    p.putBool("emerg", s.emergency);
    p.putUChar("overKm", s.overhead_km);
    p.putBool("night", s.night);
    p.putUChar("nightOn", s.night_start);
    p.putUChar("nightOff", s.night_end);
    p.putString("tz", s.tz);
    p.putBool("mqtt", s.mqtt);
    p.putString("mqHost", s.mqtt_host);
    p.putUShort("mqPort", s.mqtt_port);
    p.putString("mqUser", s.mqtt_user);
    p.putString("mqPass", s.mqtt_pass);
    p.putBool("weather", s.weather);
    p.putBool("idleStats", s.idle_stats);
    p.putBool("climb", s.climb_arrows);
    p.putBool("sweep", s.sweep);
    p.putBool("detail", s.detail_card);
    p.putBool("watch", s.watch);
    p.putString("watchlist", s.watchlist);
    p.putBool("mqCtl", s.mqtt_control);
    p.putBool("messages", s.messages);
    p.putBool("ota", s.ota);
    p.putBool("backupSrc", s.backup_sources);
    p.putBool("nightRst", s.nightly_restart);
    p.putUChar("labelN", s.label_count);
    p.putBool("shortLbl", s.short_labels);
    p.putUChar("rstHour", s.restart_hour);
  });
  Serial.println("Settings saved");
}

bool watchlistMatches(const char* type, const char* callsign, const char* reg,
                      const char* hex) {
  if (!s_settings.watch) return false;
  char list[sizeof(s_settings.watchlist)];
  strncpy(list, s_settings.watchlist, sizeof(list));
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

void optionsReset() {
  lock();
  s_settings = Settings();
  ++s_generation;
  unlock();
  withPrefs(false, [](Preferences& p) { p.clear(); });
}

}  // namespace ui::radar
