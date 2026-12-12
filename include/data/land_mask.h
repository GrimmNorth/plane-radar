#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace data::land {

// 0.5 degree land/sea bitmap (see scripts/build_land_mask.py).
constexpr int kW = 720;
constexpr int kH = 360;
constexpr size_t kBytes = static_cast<size_t>(kW) * kH / 8;

extern const uint8_t kBits[kBytes];

/** True when the point is land. Latitude -90..90, longitude any (wrapped). */
inline bool isLand(float lat_deg, float lon_deg) {
  int y = static_cast<int>((90.0f - lat_deg) * (kH / 180.0f));
  if (y < 0) y = 0;
  if (y >= kH) y = kH - 1;
  float lon = std::fmod(lon_deg + 180.0f, 360.0f);
  if (lon < 0.0f) lon += 360.0f;
  int x = static_cast<int>(lon * (kW / 360.0f));
  if (x >= kW) x = kW - 1;
  const size_t bit = static_cast<size_t>(y) * kW + static_cast<size_t>(x);
  return (kBits[bit >> 3] >> (7 - (bit & 7))) & 1;
}

}  // namespace data::land
