#include "services/radar_location.h"

#include <cmath>
#include <cstdio>

#include <Preferences.h>
#include <cstdlib>
#include <cstring>

#include "config.h"

namespace services::location {

namespace {

constexpr char kPrefsNamespace[] = "radar";
constexpr char kKeyLat[] = "lat";
constexpr char kKeyLon[] = "lon";
constexpr char kKeyCurName[] = "curname";

// Saved places: keys p<i>n (name), p<i>la, p<i>lo, p<i>tz.
// The earlier single "my place" (mylat, mylon, mytz) becomes place 0.
constexpr char kKeyMyLat[] = "mylat";
constexpr char kKeyMyLon[] = "mylon";
constexpr char kKeyMyTz[] = "mytz";

struct SavedPlace {
  bool used = false;
  char name[kPlaceNameMax + 1] = "";
  double lat = 0.0;
  double lon = 0.0;
  char tz[48] = "";
};
SavedPlace s_places[kMaxPlaces];
char s_cur_name[kPlaceNameMax + 1] = "";

void placeKey(char* out, size_t len, int i, const char* suffix) {
  snprintf(out, len, "p%d%s", i, suffix);
}

/** Keep letters, digits, spaces and a few marks; trim; at most 16 characters. */
void cleanName(const char* in, char* out) {
  size_t n = 0;
  if (in != nullptr) {
    for (; *in != '\0' && n < kPlaceNameMax; ++in) {
      const char c = *in;
      const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                      (c >= 'a' && c <= 'z') || c == ' ' || c == '-' ||
                      c == '_' || c == '.' || c == '\'';
      if (!ok) continue;
      if (c == ' ' && n == 0) continue;  // no leading space
      out[n++] = c;
    }
  }
  while (n > 0 && out[n - 1] == ' ') --n;  // no trailing space
  out[n] = '\0';
}

void writePlace(int i) {
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  char k[8];
  placeKey(k, sizeof(k), i, "n");
  prefs.putString(k, s_places[i].name);
  placeKey(k, sizeof(k), i, "la");
  prefs.putDouble(k, s_places[i].lat);
  placeKey(k, sizeof(k), i, "lo");
  prefs.putDouble(k, s_places[i].lon);
  placeKey(k, sizeof(k), i, "tz");
  prefs.putString(k, s_places[i].tz);
  prefs.end();
}

void removePlaceKeys(Preferences& prefs, int i) {
  char k[8];
  placeKey(k, sizeof(k), i, "n");
  prefs.remove(k);
  placeKey(k, sizeof(k), i, "la");
  prefs.remove(k);
  placeKey(k, sizeof(k), i, "lo");
  prefs.remove(k);
  placeKey(k, sizeof(k), i, "tz");
  prefs.remove(k);
}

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
  prefs.getString(kKeyCurName, s_cur_name, sizeof(s_cur_name));
  bool any = false;
  for (int i = 0; i < kMaxPlaces; ++i) {
    char k[8];
    placeKey(k, sizeof(k), i, "la");
    const bool has_la = prefs.isKey(k);
    placeKey(k, sizeof(k), i, "lo");
    if (!has_la || !prefs.isKey(k)) continue;
    placeKey(k, sizeof(k), i, "la");
    const double plat = prefs.getDouble(k, 0.0);
    placeKey(k, sizeof(k), i, "lo");
    const double plon = prefs.getDouble(k, 0.0);
    if (!validLatLon(plat, plon)) continue;
    SavedPlace& pl = s_places[i];
    pl.used = true;
    pl.lat = plat;
    pl.lon = plon;
    placeKey(k, sizeof(k), i, "n");
    prefs.getString(k, pl.name, sizeof(pl.name));
    placeKey(k, sizeof(k), i, "tz");
    prefs.getString(k, pl.tz, sizeof(pl.tz));
    any = true;
  }
  // The earlier single "my place" becomes the first saved place.
  bool migrate = false;
  if (!any && prefs.isKey(kKeyMyLat) && prefs.isKey(kKeyMyLon)) {
    const double mlat = prefs.getDouble(kKeyMyLat, 0.0);
    const double mlon = prefs.getDouble(kKeyMyLon, 0.0);
    if (validLatLon(mlat, mlon)) {
      SavedPlace& pl = s_places[0];
      pl.used = true;
      pl.lat = mlat;
      pl.lon = mlon;
      strncpy(pl.name, "My place", sizeof(pl.name) - 1);
      prefs.getString(kKeyMyTz, pl.tz, sizeof(pl.tz));
      migrate = true;
    }
  }
  prefs.end();
  if (migrate) {
    writePlace(0);
    Preferences wp;
    wp.begin(kPrefsNamespace, false);
    wp.remove(kKeyMyLat);
    wp.remove(kKeyMyLon);
    wp.remove(kKeyMyTz);
    wp.end();
  }
}

bool placeUsed(int i) { return i >= 0 && i < kMaxPlaces && s_places[i].used; }
const char* placeName(int i) { return placeUsed(i) ? s_places[i].name : ""; }
double placeLat(int i) { return placeUsed(i) ? s_places[i].lat : 0.0; }
double placeLon(int i) { return placeUsed(i) ? s_places[i].lon : 0.0; }
const char* placeTz(int i) { return placeUsed(i) ? s_places[i].tz : ""; }

bool savePlace(const char* name, const char* tz_posix) {
  char clean[kPlaceNameMax + 1];
  cleanName(name, clean);
  if (clean[0] == '\0') return false;
  int slot = -1;
  for (int i = 0; i < kMaxPlaces; ++i) {
    if (s_places[i].used && strcmp(s_places[i].name, clean) == 0) {
      slot = i;  // same name: replace it
      break;
    }
  }
  if (slot < 0) {
    for (int i = 0; i < kMaxPlaces; ++i) {
      if (!s_places[i].used) {
        slot = i;
        break;
      }
    }
  }
  if (slot < 0) return false;  // full
  SavedPlace& pl = s_places[slot];
  pl.used = true;
  strncpy(pl.name, clean, sizeof(pl.name) - 1);
  pl.name[sizeof(pl.name) - 1] = '\0';
  pl.lat = s_lat;
  pl.lon = s_lon;
  strncpy(pl.tz, tz_posix != nullptr ? tz_posix : "", sizeof(pl.tz) - 1);
  pl.tz[sizeof(pl.tz) - 1] = '\0';
  writePlace(slot);
  Serial.printf("Place saved: %s\n", pl.name);
  return true;
}

void forgetPlace(int i) {
  if (!placeUsed(i)) return;
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  removePlaceKeys(prefs, i);
  prefs.end();
  s_places[i] = SavedPlace();
}

const char* currentName() { return s_cur_name; }

void setCurrentName(const char* name) {
  // Clean first (letters, digits, a few marks), then shorten at a word break
  // if it is longer than the screen label allows.
  char full[48];
  size_t n = 0;
  if (name != nullptr) {
    for (; *name != '\0' && n < sizeof(full) - 1; ++name) {
      const char c = *name;
      const bool ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                      (c >= 'a' && c <= 'z') || c == ' ' || c == '-' ||
                      c == '_' || c == '.' || c == '\'';
      if (!ok) continue;
      if (c == ' ' && n == 0) continue;
      full[n++] = c;
    }
  }
  while (n > 0 && full[n - 1] == ' ') --n;
  full[n] = '\0';
  if (n > kPlaceNameMax) {
    size_t cut = kPlaceNameMax;
    for (size_t k = kPlaceNameMax; k > 0; --k) {
      if (full[k] == ' ') {
        cut = k;
        break;
      }
    }
    full[cut] = '\0';
    n = cut;
    while (n > 0 && full[n - 1] == ' ') full[--n] = '\0';
  }
  if (strcmp(full, s_cur_name) == 0) return;
  strncpy(s_cur_name, full, sizeof(s_cur_name) - 1);
  s_cur_name[sizeof(s_cur_name) - 1] = '\0';
  Preferences prefs;
  prefs.begin(kPrefsNamespace, false);
  if (s_cur_name[0] == '\0') {
    prefs.remove(kKeyCurName);
  } else {
    prefs.putString(kKeyCurName, s_cur_name);
  }
  prefs.end();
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
  prefs.remove(kKeyCurName);
  s_cur_name[0] = '\0';
  for (int i = 0; i < kMaxPlaces; ++i) {
    removePlaceKeys(prefs, i);
    s_places[i] = SavedPlace();
  }
  prefs.end();
  s_lat = config::kDefaultRadarLat;
  s_lon = config::kDefaultRadarLon;
}

}  // namespace services::location
