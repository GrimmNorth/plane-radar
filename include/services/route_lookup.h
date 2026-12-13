#pragma once

#include <cstddef>
#include <cstdint>

namespace services::routes {

/**
 * Origin/destination lookup by callsign (adsbdb.com), cached in RAM.
 * ADS-B itself doesn't carry routes, so this is a separate, slow-changing
 * lookup: each callsign is fetched once and kept until evicted.
 */

/** Create the internal lock. Call once at boot. */
void init();

/**
 * Copy the cached route for `callsign` (e.g. "LHR>JFK") into `out`.
 * Returns false if unknown or not looked up yet. Thread-safe, never blocks on
 * the network.
 */
bool cachedRoute(const char* callsign, char* out, size_t out_len);

/** Airport positions behind a cached route: out = {from_lat, from_lon,
 *  to_lat, to_lon}. False when the route or its positions are unknown. */
bool cachedRouteEnds(const char* callsign, float out[4]);

/**
 * Queue-free lookup step, called from the fetch task: looks up at most
 * `max_lookups` callsigns from the current aircraft list that aren't cached.
 */
void lookupMissing(size_t max_lookups);

/** Fuller route record for the plane info card. Empty strings when unknown. */
struct Details {
  char airline[26];      // e.g. "KLM Royal Dutch Airlines"
  char airline_code[4];  // ICAO airline code, e.g. "KLM"
  char from_code[5];     // IATA (else ICAO) airport code, e.g. "AMS"
  char from_city[18];    // e.g. "Amsterdam"
  char to_code[5];
  char to_city[18];
  // ISO 3166 country of each airport ("IE", "US"), for the globe's flags.
  // Empty when unknown (e.g. when only hexdb knew the route).
  char from_country[3];
  char to_country[3];
  // Airport positions (degrees) for the route globe; valid when has_coords.
  float from_lat, from_lon, to_lat, to_lon;
  bool has_coords;
};

enum class DetailState : uint8_t { kNone, kPending, kFound, kNotFound };

/**
 * Plane info card: ask for `callsign`'s details. Never blocks: the fetch task
 * picks the request up within a fraction of a second (lookupWanted). Returns
 * the current state, filling `out` when found.
 */
DetailState details(const char* callsign, Details* out);

/** Fetch task: run any pending details request. Cheap when there's none. */
void lookupWanted();

}  // namespace services::routes
