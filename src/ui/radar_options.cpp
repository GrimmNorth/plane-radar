#include "ui/radar_options.h"

#include <Arduino.h>
#include <Preferences.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstring>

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
  if (s.mqtt_port == 0) s.mqtt_port = 1883;
  s.tz[sizeof(s.tz) - 1] = '\0';
  s.mqtt_host[sizeof(s.mqtt_host) - 1] = '\0';
  s.mqtt_user[sizeof(s.mqtt_user) - 1] = '\0';
  s.mqtt_pass[sizeof(s.mqtt_pass) - 1] = '\0';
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
  });
  Serial.println("Settings saved");
}

void optionsReset() {
  lock();
  s_settings = Settings();
  ++s_generation;
  unlock();
  withPrefs(false, [](Preferences& p) { p.clear(); });
}

}  // namespace ui::radar
