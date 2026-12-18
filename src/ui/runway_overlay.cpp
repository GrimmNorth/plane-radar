#include "ui/runway_overlay.h"

#include <lgfx/v1/lgfx_fonts.hpp>

#include <cmath>
#include <cstdlib>

#include "data/large_airports.h"
#include "hardware/display_font.h"
#include "services/radar_location.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"
#include "ui/radar_theme.h"

namespace ui::runway {
namespace {

constexpr float kKmPerDeg = 111.0f;
constexpr size_t kMaxAirportLabels = 32;

bool s_runway_label_ready = false;
bool s_runway_label_use_vlw = false;
float s_runway_label_vlw_size = 0.38f;
const lgfx::GFXfont* s_runway_label_gfx = &fonts::FreeSansBold12pt7b;

int measureVlwHeight(lgfx::LGFXBase& gfx, float size) {
  gfx.setTextSize(size);
  return gfx.fontHeight();
}

float findVlwSizeForHeight(lgfx::LGFXBase& gfx, int target_px) {
  float lo = 0.2f;
  float hi = 3.0f;
  for (int i = 0; i < 14; ++i) {
    const float mid = (lo + hi) * 0.5f;
    if (measureVlwHeight(gfx, mid) < target_px) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return hi;
}

void initRunwayLabelStyle(lgfx::LGFXBase& gfx) {
  static uint8_t scale_used = 0;
  if (s_runway_label_ready && scale_used == radar::settings().text_scale) {
    return;
  }
  scale_used = radar::settings().text_scale;

  const int target = radar::scaledTextPx(radar::kRunwayLabelHeightPx);
  if (displayFontIsSmooth()) {
    s_runway_label_use_vlw = true;
    s_runway_label_vlw_size = findVlwSizeForHeight(gfx, target);
  } else {
    s_runway_label_gfx = &fonts::FreeSansBold12pt7b;
    s_runway_label_use_vlw = false;
  }
  s_runway_label_ready = true;
}

void applyRunwayLabelStyle(lgfx::LGFXBase& gfx) {
  if (s_runway_label_use_vlw) {
    displayFontSetSmoothSize(gfx, s_runway_label_vlw_size);
  } else {
    displayFontSetBitmap(gfx, s_runway_label_gfx);
  }
}

float e7ToDeg(int32_t e7) { return static_cast<float>(e7) * 1e-7f; }

void offsetKmFromCenter(float lat, float lon, float* dx_km, float* dy_km,
                        float* dist_km) {
  // Longitude degrees shrink toward the poles; scale by cos(latitude) so
  // east-west distance isn't overstated away from the equator.
  const float east_km = static_cast<float>(lon - services::location::lon()) *
                        kKmPerDeg * services::location::cosLat();
  const float north_km =
      static_cast<float>(lat - services::location::lat()) * kKmPerDeg;
  radar::rotateForFacing(east_km, north_km, dx_km, dy_km);
  *dist_km = sqrtf(east_km * east_km + north_km * north_km);
}

void latLonToScreen(float lat, float lon, int* out_x, int* out_y) {
  const float outer_km = radar::rangeCurrent().outer_km;
  const float px_per_km =
      static_cast<float>(radar::kGridOuterRadius) / outer_km;

  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);

  *out_x = radar::kCenterX + static_cast<int>(lroundf(dx_km * px_per_km));
  *out_y = radar::kCenterY - static_cast<int>(lroundf(dy_km * px_per_km));
}

int distSqFromCenter(int x, int y) {
  const int dx = x - radar::kCenterX;
  const int dy = y - radar::kCenterY;
  return dx * dx + dy * dy;
}

void clipPointToOuterRing(int x0, int y0, int* x1, int* y1) {
  const int max_r = radar::kGridOuterRadius;
  const int max_r_sq = max_r * max_r;
  if (distSqFromCenter(*x1, *y1) <= max_r_sq) {
    return;
  }

  const int dx = *x1 - x0;
  const int dy = *y1 - y0;
  float t = 1.0f;
  for (int step = 0; step < 20; ++step) {
    const int px = x0 + static_cast<int>(lroundf(dx * t));
    const int py = y0 + static_cast<int>(lroundf(dy * t));
    if (distSqFromCenter(px, py) <= max_r_sq) {
      *x1 = px;
      *y1 = py;
      return;
    }
    t -= 0.05f;
    if (t <= 0.0f) {
      *x1 = x0;
      *y1 = y0;
      return;
    }
  }
}

bool segmentIntersectsDisc(int x0, int y0, int x1, int y1) {
  // Floating point: with whole numbers, b * b - 4 * a * c overflowed for a
  // runway whose far end is well off-screen, drawing stray fragments.
  const float cx = static_cast<float>(radar::kCenterX);
  const float cy = static_cast<float>(radar::kCenterY);
  const float r = static_cast<float>(radar::kGridOuterRadius);
  const float fx = static_cast<float>(x0) - cx;
  const float fy = static_cast<float>(y0) - cy;
  const float dx = static_cast<float>(x1 - x0);
  const float dy = static_cast<float>(y1 - y0);
  const float r_sq = r * r;
  if (fx * fx + fy * fy <= r_sq) return true;
  const float ex = fx + dx;
  const float ey = fy + dy;
  if (ex * ex + ey * ey <= r_sq) return true;
  const float a = dx * dx + dy * dy;
  if (a == 0.0f) return false;
  const float b = 2.0f * (fx * dx + fy * dy);
  const float c = fx * fx + fy * fy - r_sq;
  const float disc = b * b - 4.0f * a * c;
  if (disc < 0.0f) return false;
  const float root = sqrtf(disc);
  const float t0 = (-b - root) / (2.0f * a);
  const float t1 = (-b + root) / (2.0f * a);
  return (t0 >= 0.0f && t0 <= 1.0f) || (t1 >= 0.0f && t1 <= 1.0f);
}

void drawBoldRunwayLabel(lgfx::LGFXBase& gfx, const char* ident, int mx, int my) {
  const int tw = gfx.textWidth(ident);
  const int th = gfx.fontHeight();
  constexpr int kPadX = radar::px(2);
  constexpr int kPadY = 1;

  gfx.setTextDatum(textdatum_t::bottom_center);
  const int left = mx - tw / 2 - kPadX;
  const int top = my - th - kPadY;
  gfx.fillRect(left, top, tw + kPadX * 2, th + kPadY, radar::kColorBackground);
  gfx.setTextColor(radar::kColorRunwayLabel, radar::kColorBackground);
  gfx.drawString(ident, mx - 1, my);
  gfx.drawString(ident, mx + 1, my);
  gfx.drawString(ident, mx, my);
}

bool drawRunwayLine(lgfx::LGFXBase& gfx, const data::large_airports::Runway& rw) {
  const float le_lat = e7ToDeg(rw.le_lat_e7);
  const float le_lon = e7ToDeg(rw.le_lon_e7);
  const float he_lat = e7ToDeg(rw.he_lat_e7);
  const float he_lon = e7ToDeg(rw.he_lon_e7);

  int x0 = 0;
  int y0 = 0;
  int x1 = 0;
  int y1 = 0;
  latLonToScreen(le_lat, le_lon, &x0, &y0);
  latLonToScreen(he_lat, he_lon, &x1, &y1);

  if (!segmentIntersectsDisc(x0, y0, x1, y1)) {
    return false;
  }

  clipPointToOuterRing(x0, y0, &x1, &y1);
  clipPointToOuterRing(x1, y1, &x0, &y0);

  gfx.drawWideLine(x0, y0, x1, y1, radar::kRunwayLineHalfWidth,
                   radar::kColorRunway);
  return true;
}

void offsetLabelFromCenter(int ax, int ay, int* lx, int* ly) {
  const int dx = ax - radar::kCenterX;
  const int dy = ay - radar::kCenterY;
  const float len = sqrtf(static_cast<float>(dx * dx + dy * dy));
  const int gap = radar::kRunwayLabelGapPx;
  if (len < 1.0f) {
    *lx = ax;
    *ly = ay - gap;
    return;
  }
  *lx = ax + static_cast<int>(lroundf(dx / len * static_cast<float>(gap)));
  *ly = ay + static_cast<int>(lroundf(dy / len * static_cast<float>(gap)));
}

void clipPointOntoOuterRing(int* x, int* y) {
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int r = radar::kGridOuterRadius;
  const int dx = *x - cx;
  const int dy = *y - cy;
  const int d_sq = dx * dx + dy * dy;
  const int r_sq = r * r;
  if (d_sq <= r_sq || d_sq == 0) {
    return;
  }
  const float scale = static_cast<float>(r) / sqrtf(static_cast<float>(d_sq));
  *x = cx + static_cast<int>(lroundf(static_cast<float>(dx) * scale));
  *y = cy + static_cast<int>(lroundf(static_cast<float>(dy) * scale));
}

void drawAirportLabel(lgfx::LGFXBase& gfx,
                      const data::large_airports::Airport& ap) {
  int ax = 0;
  int ay = 0;
  latLonToScreen(e7ToDeg(ap.lat_e7), e7ToDeg(ap.lon_e7), &ax, &ay);
  clipPointOntoOuterRing(&ax, &ay);

  int lx = 0;
  int ly = 0;
  offsetLabelFromCenter(ax, ay, &lx, &ly);
  drawBoldRunwayLabel(gfx, ap.ident, lx, ly);
}

// Runways near the radar. Checking all ~4,500 airports is only needed when
// the location, range or medium-airport setting changes, not on every frame.
constexpr size_t kMaxNearbyRunways = 160;
uint16_t s_nearby[kMaxNearbyRunways];
size_t s_nearby_count = 0;
bool s_nearby_overflow = false;  // more than fit: fall back to a full scan
bool s_nearby_valid = false;
double s_nearby_lat = 0.0;
double s_nearby_lon = 0.0;
float s_nearby_radius_km = 0.0f;
bool s_nearby_medium = false;

bool airportInRange(uint16_t ap_idx, float radius_km, bool medium) {
  const auto& ap = data::large_airports::kAirports[ap_idx];
  if (ap.medium && !medium) return false;
  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(e7ToDeg(ap.lat_e7), e7ToDeg(ap.lon_e7), &dx_km, &dy_km,
                     &dist_km);
  return dist_km <= radius_km;
}

void refreshNearbyRunways(float radius_km, bool medium) {
  const double lat = services::location::lat();
  const double lon = services::location::lon();
  if (s_nearby_valid && lat == s_nearby_lat && lon == s_nearby_lon &&
      radius_km == s_nearby_radius_km && medium == s_nearby_medium) {
    return;
  }
  s_nearby_valid = true;
  s_nearby_lat = lat;
  s_nearby_lon = lon;
  s_nearby_radius_km = radius_km;
  s_nearby_medium = medium;
  s_nearby_count = 0;
  s_nearby_overflow = false;

  // Runways are grouped by airport, so the range check runs once per airport.
  int current = -1;
  bool in_range = false;
  for (size_t i = 0; i < data::large_airports::kRunwayCount; ++i) {
    const uint16_t ap_idx = data::large_airports::kRunways[i].airport_idx;
    if (static_cast<int>(ap_idx) != current) {
      current = ap_idx;
      in_range = airportInRange(ap_idx, radius_km, medium);
    }
    if (!in_range) continue;
    if (s_nearby_count == kMaxNearbyRunways) {
      s_nearby_overflow = true;
      break;
    }
    s_nearby[s_nearby_count++] = static_cast<uint16_t>(i);
  }
}

}  // namespace

void drawLargeAirportRunways(lgfx::LGFXBase& gfx) {
  if (!radar::showRunways()) {
    return;
  }
  // No runways for the default place: they would not be the user's.
  if (services::location::isFactoryDefault()) {
    return;
  }
  displayFontEnsureLoaded(gfx);
  const float radius_km = radar::fetchRadiusKm();
  const bool medium = radar::settings().medium_airports;
  refreshNearbyRunways(radius_km, medium);

  uint16_t label_airports[kMaxAirportLabels];
  size_t label_count = 0;

  const size_t total = s_nearby_overflow ? data::large_airports::kRunwayCount
                                         : s_nearby_count;
  int current = -1;
  bool in_range = true;
  bool labelled = false;
  for (size_t k = 0; k < total; ++k) {
    const size_t i = s_nearby_overflow ? k : s_nearby[k];
    const auto& rw = data::large_airports::kRunways[i];
    const uint16_t ap_idx = rw.airport_idx;
    if (static_cast<int>(ap_idx) != current) {
      current = ap_idx;
      labelled = false;
      if (s_nearby_overflow) in_range = airportInRange(ap_idx, radius_km, medium);
    }
    if (!in_range) {
      continue;
    }
    if (!drawRunwayLine(gfx, rw)) {
      continue;
    }
    if (!labelled && label_count < kMaxAirportLabels) {
      labelled = true;
      label_airports[label_count++] = ap_idx;
    }
  }

  if (label_count == 0) {
    return;
  }

  initRunwayLabelStyle(gfx);
  applyRunwayLabelStyle(gfx);
  for (size_t i = 0; i < label_count; ++i) {
    drawAirportLabel(gfx, data::large_airports::kAirports[label_airports[i]]);
  }
}

}  // namespace ui::runway
