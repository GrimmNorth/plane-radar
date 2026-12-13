#pragma once

#include <cstddef>
#include <cstdint>

#include "config.h"

/** Country flags for the plane info card, chosen from the aircraft's ICAO
 *  24-bit address (each country is allocated its own blocks). */
namespace ui::flags {

struct Block {
  uint32_t start;  // inclusive
  uint32_t end;    // inclusive
  uint8_t flag;    // index into the flag pictures
};

namespace data {
extern const uint8_t kFlagCount;
extern const char kIso[];  // two lower-case letters per flag, in flag order
extern const Block kBlocks[];
extern const size_t kBlockCount;
}  // namespace data

/** Flag size in pixels (3:2), drawn at its own size on each model. */
constexpr int kFlagW = config::kBoardL ? 36 : 24;
constexpr int kFlagH = config::kBoardL ? 24 : 16;

/**
 * The flag of the country an aircraft is registered in, from its hex address
 * (e.g. "4ca7b4"): kFlagW x kFlagH RGB332 pixels, ready for pushImage, or
 * nullptr if the address isn't in a known block.
 */
const uint8_t* flagForHex(const char* hex);

/**
 * The flag for a country's ISO 3166 alpha-2 code ("IE", "us": any case), same
 * format as flagForHex, or nullptr when the code is empty or has no flag.
 */
const uint8_t* flagForCountry(const char* iso2);

}  // namespace ui::flags
