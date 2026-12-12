#pragma once

namespace data {

/** Readable name for an ICAO aircraft type code ("B738" -> "Boeing 737-800"),
 *  or nullptr when the code isn't in the built-in table. Case-sensitive;
 *  ADS-B type codes are upper case. */
const char* aircraftTypeName(const char* icao);

}  // namespace data
