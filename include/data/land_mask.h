#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace data::land {

// 0.5 degree land/sea map, run-length encoded per row (see
// scripts/build_land_mask.py): row y's runs, alternating sea, land, sea...,
// start at kRuns[kRowStart[y]] and add up to kW.
constexpr int kW = 720;
constexpr int kH = 360;

extern const uint16_t kRowStart[kH + 1];
extern const uint16_t kRuns[];

/** True when the point is land. Latitude -90..90, longitude any (wrapped). */
inline bool isLand(float lat_deg, float lon_deg) {
  int y = static_cast<int>((90.0f - lat_deg) * (kH / 180.0f));
  if (y < 0) y = 0;
  if (y >= kH) y = kH - 1;
  float lon = std::fmod(lon_deg + 180.0f, 360.0f);
  if (lon < 0.0f) lon += 360.0f;
  int x = static_cast<int>(lon * (kW / 360.0f));
  if (x >= kW) x = kW - 1;
  const uint16_t* run = kRuns + kRowStart[y];
  int end = 0;
  bool land = false;
  for (;;) {
    end += *run++;
    if (x < end) return land;
    land = !land;
  }
}

}  // namespace data::land
