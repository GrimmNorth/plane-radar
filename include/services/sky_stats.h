#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>

namespace services::stats {

/** Running totals for the current local day (reset at midnight). */
struct DayStats {
  uint16_t planes;    // unique aircraft seen
  uint16_t military;  // unique military aircraft seen
  int32_t highest_ft;
  char highest_cs[9];
  int16_t fastest_kt;
  char fastest_cs[9];
  int32_t lowest_ft;  // lowest airborne (> 0 ft); -1 if none yet
  char lowest_cs[9];
  float closest_km;   // -1 if none yet
  char closest_cs[9];
};

/** One row of the spotted log. */
struct LogEntry {
  char hex[7];
  char callsign[9];
  char type[5];
  char route[12];
  time_t first_seen;  // 0 if the clock wasn't synced yet
  unsigned long last_seen_ms;
  float closest_km;
  int32_t alt_at_closest_ft;  // INT32_MIN if unknown
  bool military;
  bool watched;
};

constexpr size_t kLogSize = 50;

/** Create the lock. Call once at boot. */
void init();

/** Fold the latest ADS-B snapshot in. Call after each successful fetch. */
void update();

DayStats today();

/** Start today's counts and the spotted log again (the radar moved to another
 *  place, so they would no longer mean anything). */
void resetForNewPlace();

/** Copy the spotted log, newest first. Returns the number copied. */
size_t copyLog(LogEntry* out, size_t max_out);

}  // namespace services::stats
