#pragma once

#include <cstddef>
#include <cstdint>

namespace services::adsb {

struct Aircraft {
  float lat;
  float lon;
  float nose_deg;
  float track_deg;
  float gs_knots;
  /** Age of the position fix at fetch time (ms), from the feed's seen_pos.
   *  Added to the elapsed time when dead-reckoning so the drawn position
   *  reflects the estimated current location, not the already-stale fix. */
  uint32_t pos_age_ms;
  char callsign[9];
  char type[5];
  char alt[12];
  /** ICAO 24-bit address, lowercase hex (e.g. "43c6f2"). */
  char hex[7];
  /** True when `callsign` came from the flight field (not the hex fallback). */
  bool has_flight;
  /** dbFlags bit 0: aircraft is in the military database. */
  bool military;
  /** Barometric (else geometric) altitude in feet; valid when alt_known. */
  int32_t alt_ft;
  bool alt_known;
  /** ADS-B emitter category, e.g. "A3" (airliner), "A7" (rotorcraft). */
  char category[3];
  /** Transponder code as sent, e.g. "7000" (empty when unknown). */
  char squawk[5];
  /** Squawking 7500/7600/7700 or a declared emergency. */
  bool emergency;
  /** Vertical rate (ft/min, + climbing); valid when rate_known. */
  int16_t baro_rate;
  bool rate_known;
  /** Registration, e.g. "G-EUPT" (empty when unknown). */
  char reg[9];
  /** Aircraft description from the feed's database, e.g. "AIRBUS A-320". */
  char desc[20];
};

constexpr size_t kMaxAircraft = 64;

/**
 * Shared scratch buffers for snapshots (kMaxAircraft entries each), so every
 * module doesn't keep its own copy. Each is used by one task only, and never
 * by two callers at once:
 *   loopScratch()  - main loop: screen drawing, detail card, web pages
 *   fetchScratch() - fetch task: route lookups, daily stats
 */
Aircraft* loopScratch();
Aircraft* fetchScratch();

/** Create the internal lock. Call once before any fetch/snapshot. */
void init();

/**
 * Copy the current aircraft into `out` (up to `max_out`) and report the fetch
 * timestamp, all under a lock — safe to call from a different thread than the
 * one running fetchUpdate(). Returns the number copied.
 */
size_t snapshotAircraft(Aircraft* out, size_t max_out,
                        unsigned long* out_last_update_ms);

size_t aircraftCount();

/**
 * Call fn for each current aircraft while holding the lock (no copy). Keep fn
 * short and don't call other adsb functions from it.
 */
using VisitFn = void (*)(const Aircraft& plane, void* ctx);
void visitAircraft(VisitFn fn, void* ctx);
const Aircraft* aircraftList();

/**
 * millis() timestamp of the last successful fetch (0 before the first). The
 * stored lat/lon are the values as of this time; callers can dead-reckon
 * newer positions from track_deg/gs_knots and the elapsed time.
 */
unsigned long lastUpdateMs();

/** Hook invoked during long HTTP I/O (e.g. wifiLoop). Optional. */
using PollFn = void (*)();
void setPollFn(PollFn fn);

/**
 * Fetch aircraft within fetch_radius_km of center_lat/lon. Uses adsb.fi, and
 * (if enabled in settings) airplanes.live / adsb.lol while adsb.fi is failing.
 */
bool fetchUpdate(double center_lat, double center_lon, float fetch_radius_km);

/** Name of the feed used for the last successful fetch. */
const char* activeSourceName();

}  // namespace services::adsb
