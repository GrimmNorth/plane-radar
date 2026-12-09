#pragma once

namespace services::extras {

struct Weather {
  bool valid;
  float temp_c;
  float wind_kmh;
  float wind_dir_deg;
  int code;  // WMO weather code
};

struct Iss {
  bool valid;
  float lat;
  float lon;
  float alt_km;
  float distance_km;  // ground distance from the radar centre
  float bearing_deg;  // true bearing from the radar centre
  bool above_horizon; // roughly in view of the radar location
};

/** Create the lock. Call once at boot. */
void init();

/**
 * Refresh weather (every 15 min) and the ISS position (every 15 s) when they
 * are enabled. Called from the fetch task; makes at most one request per call.
 */
void tick();

Weather weather();
Iss iss();

/** Short text for a WMO weather code, e.g. "Rain". */
const char* weatherText(int code);

}  // namespace services::extras
