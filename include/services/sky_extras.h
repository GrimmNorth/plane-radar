#pragma once

namespace services::extras {

struct Weather {
  bool valid;
  float temp_c;
  float wind_kmh;
  float wind_dir_deg;
  int code;  // WMO weather code
};

/** Create the lock. Call once at boot. */
void init();

/**
 * Refresh the weather (every 30 min) when it is enabled. Called from the
 * fetch task; makes at most one request per call.
 */
void tick();

Weather weather();

/** Short text for a WMO weather code, e.g. "Rain". */
const char* weatherText(int code);

}  // namespace services::extras
