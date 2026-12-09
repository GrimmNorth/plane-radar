#pragma once

#include <cstddef>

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

/** Extra detail from adsbdb (empty strings when unknown / from hexdb). */
struct RouteDetails {
  char route[12];
  char airline[24];
  char from_city[18];
  char to_city[18];
};

/** Full cached details for the detail card. Returns false if none. */
bool cachedDetails(const char* callsign, RouteDetails* out);

/**
 * Queue-free lookup step, called from the fetch task: looks up at most
 * `max_lookups` callsigns from the current aircraft list that aren't cached.
 */
void lookupMissing(size_t max_lookups);

}  // namespace services::routes
