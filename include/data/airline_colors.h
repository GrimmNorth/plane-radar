#pragma once

#include <cstdint>

namespace data {

/**
 * Livery colours of an airline for the little tail-fin chip on the plane info
 * card: `airline_icao` is the 3-letter ICAO airline code ("EIN"). Returns a
 * pointer to `*count` (1 to 3) RGB triples, or nullptr when the airline isn't
 * in the table.
 */
const uint8_t (*airlineColors(const char* airline_icao, uint8_t* count))[3];

}  // namespace data
