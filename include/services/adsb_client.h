#pragma once

#include <cstddef>
#include <cstdint>

namespace services::adsb {

// Fields are ordered largest first so the compiler adds no padding: three
// copies of up to 64 of these are kept, so every byte counts.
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
  /** Barometric (else geometric) altitude in feet; valid when alt_known. */
  int32_t alt_ft;
  /** Vertical rate (ft/min, + climbing); valid when rate_known. */
  int16_t baro_rate;
  char callsign[9];
  char type[5];
  /** ICAO 24-bit address, lowercase hex (e.g. "43c6f2"). */
  char hex[7];
  /** Registration, e.g. "G-EUPT" (empty when unknown). */
  char reg[9];
  /** ADS-B emitter category, e.g. "A3" (airliner), "A7" (rotorcraft). */
  char category[3];
  /** Transponder code as sent, e.g. "7000" (empty when unknown). */
  char squawk[5];
  /** True when `callsign` came from the flight field (not the hex fallback). */
  bool has_flight;
  /** dbFlags bit 0: aircraft is in the military database. */
  bool military;
  bool alt_known;
  /** Reported on the ground (shown as "GND"). */
  bool on_ground;
  /** Squawking 7500/7600/7700 or a declared emergency. */
  bool emergency;
  bool rate_known;
  /** Matches the watchlist (worked out once per fetch, not every frame). */
  bool watched;
  /** Turn rate in kTurnStepDps steps (+ = turning right), estimated from how
   *  the track changed since the last fetch; 0 = flying straight or unknown. */
  int8_t turn_q;
};

/** Size of one turn_q step, in degrees per second. */
constexpr float kTurnStepDps = 0.25f;

constexpr size_t kMaxAircraft = 64;

/** Altitude label for a tag: "12000 ft", "GND", or "" if unknown. Worked out
 *  when drawing rather than stored, to keep each aircraft record small. */
void formatAltitude(const Aircraft& a, char* out, size_t len);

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

/** The radar's centre moved: drop the old aircraft now and have the fetch
 *  task fetch again straight away instead of waiting out its interval. */
void refreshNow();
/** Fetch task: true once after refreshNow(); wake from the wait if so. */
bool takeRefreshRequest();

/**
 * Fetch aircraft within fetch_radius_km of center_lat/lon. Uses adsb.fi, and
 * (if enabled in settings) adsb.lol while adsb.fi is failing.
 */
bool fetchUpdate(double center_lat, double center_lon, float fetch_radius_km);

/** Name of the feed used for the last successful fetch. */
const char* activeSourceName();

}  // namespace services::adsb
