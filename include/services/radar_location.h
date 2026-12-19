#pragma once

#include <cstddef>

namespace services::location {

/** Load saved lat/lon from NVS, or use config defaults. Call once before WiFi setup. */
void init();

/** Factory defaults when nothing is stored (also used for portal field prefill). */
double lat();
double lon();

/** Saved places: a handful of named spots (kept on the radar only), so trying
 *  a busy airspace can be undone and a radar can be moved between places. */
constexpr int kMaxPlaces = 5;
constexpr size_t kPlaceNameMax = 16;
bool placeUsed(int i);
const char* placeName(int i);
double placeLat(int i);
double placeLon(int i);
const char* placeTz(int i);
/** Remember the current location and this POSIX time zone under a name. The
 *  same name replaces its place. False if the name is empty or all slots are
 *  taken by other names. */
bool savePlace(const char* name, const char* tz_posix);
void forgetPlace(int i);

/** The name of where the radar is now (a busy airspace or a saved place),
 *  shown on the radar when the option is on. Empty when unknown. Kept in
 *  flash; cleared when the location is moved by hand. */
const char* currentName();
void setCurrentName(const char* name);

/** True while the location is still the factory default (nobody has set one). */
bool isFactoryDefault();

/** cos(latitude): scales longitude degrees to km. Cached until lat changes. */
float cosLat();

/** Parse portal strings, validate, persist to NVS, update runtime values. */
bool saveFromStrings(const char* lat_str, const char* lon_str);

/** Clear stored coordinates (e.g. with WiFi credential reset). */
void clear();

}  // namespace services::location
