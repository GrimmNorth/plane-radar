#include "ui/radar_options.h"

#include <Arduino.h>
#include <Preferences.h>

#include <cstdlib>
#include <cstring>

namespace ui::radar {

namespace {

constexpr char kPrefsNamespace[] = "radaropts";
constexpr char kKeyMaxAlt[] = "maxAlt";
constexpr char kKeyFacing[] = "facing";
constexpr char kKeyMil[] = "mil";
constexpr char kKeyMilFlash[] = "milFlash";
constexpr char kKeyRoutes[] = "routes";

int32_t s_max_alt_ft = 0;
uint8_t s_facing = 0;
bool s_highlight_mil = true;
bool s_flash_mil = false;
bool s_show_routes = true;

bool checkboxChecked(const char* value) {
  if (value == nullptr || value[0] == '\0') {
    return false;
  }
  if ((value[0] == 'T' || value[0] == 't') && value[1] == '\0') {
    return true;
  }
  return strcmp(value, "on") == 0;
}

template <typename Fn>
void withPrefs(bool read_only, Fn fn) {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, read_only)) {
    return;
  }
  fn(prefs);
  prefs.end();
}

}  // namespace

void optionsInit() {
  withPrefs(true, [](Preferences& p) {
    s_max_alt_ft = p.getInt(kKeyMaxAlt, 0);
    s_facing = p.getUChar(kKeyFacing, 0);
    s_highlight_mil = p.getBool(kKeyMil, true);
    s_flash_mil = p.getBool(kKeyMilFlash, false);
    s_show_routes = p.getBool(kKeyRoutes, true);
  });
  if (s_facing > 3) s_facing = 0;
  if (s_max_alt_ft < 0) s_max_alt_ft = 0;
}

int32_t maxAltitudeFt() { return s_max_alt_ft; }
uint8_t facing() { return s_facing; }
bool highlightMilitary() { return s_highlight_mil; }
bool flashOnMilitary() { return s_flash_mil; }
bool showRoutes() { return s_show_routes; }

void saveMaxAltitudeFromPortal(const char* value) {
  long v = (value != nullptr) ? strtol(value, nullptr, 10) : 0;
  if (v < 0 || v > 60000) v = 0;
  s_max_alt_ft = static_cast<int32_t>(v);
  withPrefs(false, [](Preferences& p) { p.putInt(kKeyMaxAlt, s_max_alt_ft); });
  if (s_max_alt_ft > 0) {
    Serial.printf("Altitude limit: %ld ft\n", static_cast<long>(s_max_alt_ft));
  } else {
    Serial.println("Altitude limit: off");
  }
}

void saveFacingFromPortal(const char* value) {
  long v = (value != nullptr) ? strtol(value, nullptr, 10) : 0;
  if (v < 0 || v > 3) v = 0;
  s_facing = static_cast<uint8_t>(v);
  withPrefs(false, [](Preferences& p) { p.putUChar(kKeyFacing, s_facing); });
  static const char* kNames[] = {"North", "East", "South", "West"};
  Serial.printf("Radar faces: %s\n", kNames[s_facing]);
}

void saveMilitaryFromPortal(const char* highlight_checkbox,
                            const char* flash_checkbox) {
  s_highlight_mil = checkboxChecked(highlight_checkbox);
  s_flash_mil = checkboxChecked(flash_checkbox);
  withPrefs(false, [](Preferences& p) {
    p.putBool(kKeyMil, s_highlight_mil);
    p.putBool(kKeyMilFlash, s_flash_mil);
  });
  Serial.printf("Military: highlight %s, flash %s\n",
                s_highlight_mil ? "on" : "off", s_flash_mil ? "on" : "off");
}

void saveRoutesFromPortal(const char* checkbox_value) {
  s_show_routes = checkboxChecked(checkbox_value);
  withPrefs(false, [](Preferences& p) { p.putBool(kKeyRoutes, s_show_routes); });
  Serial.printf("Routes: %s\n", s_show_routes ? "on" : "off");
}

void optionsReset() {
  s_max_alt_ft = 0;
  s_facing = 0;
  s_highlight_mil = true;
  s_flash_mil = false;
  s_show_routes = true;
  withPrefs(false, [](Preferences& p) { p.clear(); });
}

}  // namespace ui::radar
