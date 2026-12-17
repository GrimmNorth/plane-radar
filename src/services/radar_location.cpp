#include "services/radar_location.h"

#include <cmath>

#include <Preferences.h>
#include <cstdlib>
#include <cstring>

#include "config.h"

namespace services::location {

namespace {

constexpr char kPrefsNamespace[] = "radar";
constexpr char kKeyLat[] = "lat";
constexpr char kKeyLon[] = "lon";

constexpr char kKeyMyLat[] = "mylat";
constexpr char kKeyMyLon[] = "mylon";
constexpr char kKeyMyTz[] = "mytz";
bool s_has_my = false;
double s_my_lat = 0.0;
double s_my_lon = 0.0;
char s_my_tz[48] = "";

double s_lat = config::kDefaultRadarLat;
double s_lon = config::kDefaultRadarLon;

bool parseCoord(const char* text, double* out) {
  if (text == nullptr || text[0] == '\0') {
    return false;
  }
  char* end = nullptr;
  const double v = strtod(text, &end);
  if (end == text || (end != nullptr && *end != '\0')) {
    return false;
  }
  *out = v;
  return true;
}

bool validLatLon(double lat, double lon) {
  return lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0;
}

void persist(double lat, double lon) {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  prefs.putDouble(kKeyLat, lat);
  prefs.putDouble(kKeyLon, lon);
  prefs.end();
  s_lat = lat;
  s_lon = lon;
}

}  // namespace

void init() {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, true);
  if (prefs.isKey(kKeyLat) && prefs.isKey(kKeyLon)) {
    const double lat = prefs.getDouble(kKeyLat, config::kDefaultRadarLat);
    const double lon = prefs.getDouble(kKeyLon, config::kDefaultRadarLon);
    if (validLatLon(lat, lon)) {
      s_lat = lat;
      s_lon = lon;
    }
  }
  if (prefs.isKey(kKeyMyLat) && prefs.isKey(kKeyMyLon)) {
    const double mlat = prefs.getDouble(kKeyMyLat, 0.0);
    const double mlon = prefs.getDouble(kKeyMyLon, 0.0);
    if (validLatLon(mlat, mlon)) {
      s_has_my = true;
      s_my_lat = mlat;
      s_my_lon = mlon;
      prefs.getString(kKeyMyTz, s_my_tz, sizeof(s_my_tz));
    }
  }
  prefs.end();
}

bool hasMyPlace() { return s_has_my; }
double myLat() { return s_my_lat; }
double myLon() { return s_my_lon; }
const char* myTz() { return s_my_tz; }

void saveMyPlace(const char* tz_posix) {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  prefs.putDouble(kKeyMyLat, s_lat);
  prefs.putDouble(kKeyMyLon, s_lon);
  prefs.putString(kKeyMyTz, tz_posix != nullptr ? tz_posix : "");
  prefs.end();
  s_has_my = true;
  s_my_lat = s_lat;
  s_my_lon = s_lon;
  strncpy(s_my_tz, tz_posix != nullptr ? tz_posix : "", sizeof(s_my_tz) - 1);
  s_my_tz[sizeof(s_my_tz) - 1] = '\0';
  Serial.println("My place saved");
}

void forgetMyPlace() {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  prefs.remove(kKeyMyLat);
  prefs.remove(kKeyMyLon);
  prefs.remove(kKeyMyTz);
  prefs.end();
  s_has_my = false;
  s_my_tz[0] = '\0';
}

bool isFactoryDefault() {
  return s_lat == config::kDefaultRadarLat && s_lon == config::kDefaultRadarLon;
}

double lat() { return s_lat; }

double lon() { return s_lon; }

float cosLat() {
  static double cached_for = 1000.0;  // impossible latitude: forces first calc
  static float value = 1.0f;
  const double lat = s_lat;
  if (lat != cached_for) {
    value = static_cast<float>(cos(lat * 0.017453292519943295));
    cached_for = lat;
  }
  return value;
}

bool saveFromStrings(const char* lat_str, const char* lon_str) {
  double lat = 0.0;
  double lon = 0.0;
  if (!parseCoord(lat_str, &lat) || !parseCoord(lon_str, &lon)) {
    return false;
  }
  if (!validLatLon(lat, lon)) {
    return false;
  }
  persist(lat, lon);
  Serial.printf("Radar location saved: %.6f, %.6f\n", lat, lon);
  return true;
}

void clear() {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  prefs.remove(kKeyLat);
  prefs.remove(kKeyLon);
  prefs.remove(kKeyMyLat);
  prefs.remove(kKeyMyLon);
  prefs.remove(kKeyMyTz);
  prefs.end();
  s_has_my = false;
  s_my_tz[0] = '\0';
  s_lat = config::kDefaultRadarLat;
  s_lon = config::kDefaultRadarLon;
}

}  // namespace services::location
