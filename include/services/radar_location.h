#pragma once

namespace services::location {

/** Load saved lat/lon from NVS, or use config defaults. Call once before WiFi setup. */
void init();

/** Factory defaults when nothing is stored (also used for portal field prefill). */
double lat();
double lon();

/** "My place": an optional second saved spot (kept on the radar only), so
 *  trying a busy airspace can be undone. Set it from the settings page. */
bool hasMyPlace();
double myLat();
double myLon();
const char* myTz();
/** Remember the current location and this POSIX time zone as "my place". */
void saveMyPlace(const char* tz_posix);
void forgetMyPlace();

/** True while the location is still the factory default (nobody has set one). */
bool isFactoryDefault();

/** cos(latitude): scales longitude degrees to km. Cached until lat changes. */
float cosLat();

/** Parse portal strings, validate, persist to NVS, update runtime values. */
bool saveFromStrings(const char* lat_str, const char* lon_str);

/** Clear stored coordinates (e.g. with WiFi credential reset). */
void clear();

}  // namespace services::location
