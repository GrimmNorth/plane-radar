#include "ui/radar_display.h"

#include <Arduino.h>
#include <lgfx/v1/lgfx_fonts.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "config.h"
#include "hardware/display.h"
#include "hardware/display_font.h"
#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/remote.h"
#include "services/sky_extras.h"
#include "services/sky_stats.h"
#include "services/radar_location.h"
#include "services/route_lookup.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"
#include "ui/radar_theme.h"
#include "ui/runway_overlay.h"

namespace ui {
namespace radar {

uint16_t kColorBackground = 0x0000;
uint16_t kColorGrid = 0x0320;
uint16_t kColorLabel = 0xFFFF;
uint16_t kColorCenter = 0xFFFF;
uint16_t kColorAircraft = 0x001F;
uint16_t kColorTrackVector = 0xFFFF;
uint16_t kColorTagType = 0x5DFF;
uint16_t kColorTagAltitude = 0xFFE0;
uint16_t kColorRunway = 0x4D5F;
uint16_t kColorRunwayLabel = 0x7DFF;
uint16_t kColorMilitary = 0xFFFF;
uint16_t kColorRoute = 0x87F0;
uint16_t kColorTrail = 0x4AF0;
uint16_t kColorFocus = 0xFF80;
uint16_t kColorEmergency = 0xF800;
uint16_t kColorClock = 0x3EED;
uint16_t kColorWatch = 0xF81F;
uint16_t kColorSweep = 0x07E0;

}  // namespace radar

namespace {

bool s_label_metrics_ready = false;
bool s_cardinal_use_vlw = false;
bool s_scale_use_vlw = false;
float s_cardinal_vlw_size = 0.56f;
float s_scale_vlw_size = 0.50f;
float s_tag_vlw_size = 0.56f;
const lgfx::GFXfont* s_cardinal_gfx = &fonts::FreeSansBold12pt7b;
const lgfx::GFXfont* s_scale_gfx = &fonts::FreeSansBold9pt7b;
const lgfx::GFXfont* s_tag_gfx = &fonts::FreeSansBold12pt7b;

bool s_tag_label_metrics_ready = false;
bool s_tag_use_vlw = false;

int s_scale_label_max_w = 0;
int s_scale_label_h = 0;

lgfx::LovyanGFX* s_draw = &tft;
LGFX_Sprite s_frame(&tft);
bool s_frame_ready = false;

class DrawScope {
 public:
  explicit DrawScope(lgfx::LovyanGFX& gfx) : prev_(s_draw) { s_draw = &gfx; }
  ~DrawScope() { s_draw = prev_; }

 private:
  lgfx::LovyanGFX* prev_;
};

int absDiff(int a, int b) { return std::abs(a - b); }

int measureGfxHeight(const lgfx::GFXfont& font) {
  tft.setFont(&font);
  tft.setTextSize(1);
  return tft.fontHeight();
}

int measureVlwHeight(float size) {
  tft.setTextSize(size);
  return tft.fontHeight();
}

float findVlwSizeForHeight(int target_px) {
  float lo = 0.25f;
  float hi = 1.2f;
  for (int i = 0; i < 16; ++i) {
    const float mid = (lo + hi) * 0.5f;
    if (measureVlwHeight(mid) < target_px) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return hi;
}

void applyScaleStyle();

const lgfx::GFXfont* pickGfxFontClosest(
    int target_px, const lgfx::GFXfont* const* candidates, size_t count) {
  const lgfx::GFXfont* best = candidates[0];
  int best_diff = absDiff(measureGfxHeight(*best), target_px);

  for (size_t i = 1; i < count; ++i) {
    const int diff = absDiff(measureGfxHeight(*candidates[i]), target_px);
    if (diff < best_diff) {
      best_diff = diff;
      best = candidates[i];
    }
  }
  return best;
}

void initLabelMetrics() {
  if (s_label_metrics_ready) {
    return;
  }

  const int cardinal_target = radar::kCardinalLabelHeightPx;

  if (displayFontIsSmooth()) {
    s_cardinal_use_vlw = true;
    s_cardinal_vlw_size = findVlwSizeForHeight(cardinal_target);
    const int cardinal_h = measureVlwHeight(s_cardinal_vlw_size);
    const int scale_target = cardinal_h - radar::kScaleBelowCardinalPx;
    s_scale_use_vlw = true;
    s_scale_vlw_size = findVlwSizeForHeight(scale_target);
  } else {
    const lgfx::GFXfont* cardinal_candidates[] = {&fonts::FreeSansBold12pt7b,
                                                  &fonts::FreeSansBold9pt7b};
    s_cardinal_gfx =
        pickGfxFontClosest(cardinal_target, cardinal_candidates, 2);
    s_cardinal_use_vlw = false;

    const int cardinal_h = measureGfxHeight(*s_cardinal_gfx);
    const int scale_target = cardinal_h - radar::kScaleBelowCardinalPx;
    const lgfx::GFXfont* scale_candidates[] = {&fonts::FreeSansBold9pt7b,
                                               &fonts::FreeSansBold12pt7b};
    s_scale_gfx = pickGfxFontClosest(scale_target, scale_candidates, 2);
    s_scale_use_vlw = false;
  }

  applyScaleStyle();
  s_scale_label_h = tft.fontHeight();
  s_scale_label_max_w = 0;
  char label[12];
  for (size_t i = 0; i < radar::kRangePresetCount; ++i) {
    for (bool miles : {false, true}) {
      radar::formatRing3Label(label, sizeof(label), radar::kRangePresets[i].ring3_km,
                              miles);
      const int w = tft.textWidth(label);
      if (w > s_scale_label_max_w) {
        s_scale_label_max_w = w;
      }
    }
  }

  s_label_metrics_ready = true;
}

void initTagLabelMetrics() {
  if (s_tag_label_metrics_ready) {
    return;
  }

  const int target = radar::kAircraftTagLabelHeightPx;
  if (displayFontIsSmooth()) {
    s_tag_use_vlw = true;
    s_tag_vlw_size = findVlwSizeForHeight(target);
  } else {
    const lgfx::GFXfont* tag_candidates[] = {&fonts::FreeSansBold12pt7b,
                                               &fonts::FreeSansBold9pt7b};
    s_tag_gfx = pickGfxFontClosest(target, tag_candidates, 2);
    s_tag_use_vlw = false;
  }

  s_tag_label_metrics_ready = true;
}

/** Logical RGB to panel colour (same R/B handling as the aircraft colour). */
uint16_t panelColor(uint8_t r, uint8_t g, uint8_t b) {
  return config::kDisplayRgbOrder ? tft.color565(b, g, r) : tft.color565(r, g, b);
}

uint16_t s_alt_colors[radar::kAltBandCount] = {};

void initPalette() {
  radar::kColorBackground = tft.color565(radar::kBgR, radar::kBgG, radar::kBgB);
  radar::kColorGrid = tft.color565(radar::kGridR, radar::kGridG, radar::kGridB);
  radar::kColorLabel = tft.color565(255, 255, 255);
  radar::kColorCenter = tft.color565(255, 255, 255);
  // GC9A01 BGR panel: swap R/B in color565 so logical red renders red on screen.
  if (config::kDisplayRgbOrder) {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftB, radar::kAircraftG, radar::kAircraftR);
  } else {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftR, radar::kAircraftG, radar::kAircraftB);
  }
  radar::kColorTrackVector =
      tft.color565(radar::kTrackR, radar::kTrackG, radar::kTrackB);
  radar::kColorTagType =
      tft.color565(radar::kTagTypeR, radar::kTagTypeG, radar::kTagTypeB);
  radar::kColorTagAltitude =
      tft.color565(radar::kTagAltR, radar::kTagAltG, radar::kTagAltB);
  radar::kColorRunway =
      tft.color565(radar::kRunwayR, radar::kRunwayG, radar::kRunwayB);
  radar::kColorRunwayLabel = tft.color565(radar::kRunwayLabelR, radar::kRunwayLabelG,
                                          radar::kRunwayLabelB);
  radar::kColorMilitary =
      tft.color565(radar::kMilitaryR, radar::kMilitaryG, radar::kMilitaryB);
  radar::kColorRoute = tft.color565(radar::kRouteR, radar::kRouteG, radar::kRouteB);
  radar::kColorTrail = panelColor(radar::kTrailR, radar::kTrailG, radar::kTrailB);
  radar::kColorFocus = panelColor(radar::kFocusR, radar::kFocusG, radar::kFocusB);
  radar::kColorEmergency = panelColor(255, 0, 0);
  radar::kColorClock = panelColor(radar::kClockR, radar::kClockG, radar::kClockB);
  radar::kColorWatch = panelColor(255, 60, 255);
  radar::kColorSweep = panelColor(70, 255, 130);
  for (int i = 0; i < radar::kAltBandCount; ++i) {
    s_alt_colors[i] = panelColor(radar::kAltBandRgb[i][0],
                                 radar::kAltBandRgb[i][1],
                                 radar::kAltBandRgb[i][2]);
  }
}

constexpr float kKmPerDeg = 111.0f;
constexpr float kDegToRad = 3.14159265f / 180.0f;

void offsetKmFromCenter(float lat, float lon, float* dx_km, float* dy_km,
                        float* dist_km) {
  // Longitude degrees shrink toward the poles; scale by cos(latitude) so
  // east-west distance isn't overstated away from the equator.
  const float center_lat_rad =
      static_cast<float>(services::location::lat()) * kDegToRad;
  const float east_km = static_cast<float>(lon - services::location::lon()) *
                        kKmPerDeg * cosf(center_lat_rad);
  const float north_km =
      static_cast<float>(lat - services::location::lat()) * kKmPerDeg;
  // Screen-space offset (right/up) for the chosen "top of screen" direction.
  radar::rotateForFacing(east_km, north_km, dx_km, dy_km);
  *dist_km = sqrtf(east_km * east_km + north_km * north_km);
}

/**
 * Dead-reckon an aircraft's position from its last-fetched fix along its ground
 * track, so it moves smoothly between ADS-B updates. Uses the same flat
 * 1° ≈ 111 km projection as offsetKmFromCenter(), so it round-trips exactly.
 */
void extrapolatedLatLon(const services::adsb::Aircraft& plane,
                        unsigned long base_ms, float* lat, float* lon) {
  *lat = plane.lat;
  *lon = plane.lon;
  if (base_ms == 0 || plane.gs_knots <= 0.0f) {
    return;
  }
  // Elapsed since the fix was measured = time since fetch + the fix's own age.
  const unsigned long elapsed_ms = (millis() - base_ms) + plane.pos_age_ms;
  const float elapsed_h = static_cast<float>(elapsed_ms) / 3600000.0f;
  const float dist_km = plane.gs_knots * 1.852f * elapsed_h;  // knots -> km
  if (dist_km <= 0.0f) {
    return;
  }
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = plane.track_deg * kDegToRad;  // track: 0 = N, 90 = E
  *lat = plane.lat + (dist_km * cosf(rad)) / kKmPerDeg;
  *lon = plane.lon + (dist_km * sinf(rad)) / kKmPerDeg;
}

float innerRingMaxKm() {
  const float outer_km = radar::rangeCurrent().outer_km;
  return outer_km * (static_cast<float>(radar::kGridOuterRadius -
                                       radar::kAircraftInsideRingInsetPx) /
                     static_cast<float>(radar::kGridOuterRadius));
}

/** Flat lat/lon as x/y: 1° ≈ 111 km, north = screen up. */
void latLonToScreen(float lat, float lon, int* out_x, int* out_y) {
  const float outer_km = radar::rangeCurrent().outer_km;
  const float px_per_km = static_cast<float>(radar::kGridOuterRadius) / outer_km;

  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);

  *out_x = radar::kCenterX + static_cast<int>(lroundf(dx_km * px_per_km));
  *out_y = radar::kCenterY - static_cast<int>(lroundf(dy_km * px_per_km));
}

bool isInsideOuterRingKm(float dist_km) { return dist_km <= innerRingMaxKm(); }

int distSqFromCenter(int x, int y) {
  const int dx = x - radar::kCenterX;
  const int dy = y - radar::kCenterY;
  return dx * dx + dy * dy;
}

bool isInsideOuterRing(int x, int y) {
  const int max_r = radar::kGridOuterRadius - radar::kAircraftInsideRingInsetPx;
  return distSqFromCenter(x, y) <= max_r * max_r;
}

/** Rim dot from true bearing; always on screen edge (even if target is 50+ km away). */
bool beyondRingEdgeDotFromLatLon(float lat, float lon, int* out_x, int* out_y) {
  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);
  if (dist_km < 0.01f) {
    return false;
  }
  if (isInsideOuterRingKm(dist_km)) {
    return false;
  }

  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int rim_r = radar::kCenterX - radar::kBeyondRingScreenMarginPx;
  const float angle_rad = atan2f(dx_km, dy_km);

  *out_x = cx + static_cast<int>(lroundf(sinf(angle_rad) * rim_r));
  *out_y = cy - static_cast<int>(lroundf(cosf(angle_rad) * rim_r));
  return true;
}

void drawBeyondRingDot(int x, int y, uint16_t color) {
  s_draw->fillSmoothCircle(x, y, radar::kBeyondRingDotRadiusPx, color);
}

bool isWatched(const services::adsb::Aircraft& plane) {
  return radar::watchlistMatches(plane.type, plane.callsign, plane.reg,
                                 plane.hex);
}

bool showAsMilitary(const services::adsb::Aircraft& plane) {
  return plane.military && radar::highlightMilitary();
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

int speedLineLengthPx(float gs_knots) {
  if (gs_knots <= 0.0f) {
    return 0;
  }

  // Fixed screen scale: 60 s horizon at gs, not tied to current range zoom.
  constexpr float kKmPerKnotPerHorizon =
      1.852f * radar::kAircraftTrackHorizonSec / 3600.0f;
  const float px =
      gs_knots * kKmPerKnotPerHorizon * radar::kGridOuterRadius /
      radar::kAircraftTrackRefOuterKm * radar::kAircraftTrackLengthScale;

  const int len = static_cast<int>(px + 0.5f);
  if (len < radar::kAircraftSpeedLineMinPx) {
    return radar::kAircraftSpeedLineMinPx;
  }
  return len;
}

void noseTip(int cx, int cy, float heading_deg, float scale, int* tip_x,
             int* tip_y) {
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = heading_deg * kDegToRad;
  const float len = radar::kAircraftNoseLenPx * scale;
  *tip_x = cx + static_cast<int>(lroundf(sinf(rad) * len));
  *tip_y = cy - static_cast<int>(lroundf(cosf(rad) * len));
}

void drawHeadingTriangle(int cx, int cy, float heading_deg, uint16_t color,
                         float scale) {
  constexpr float kDegToRad = 0.01745329252f;
  const float rad = heading_deg * kDegToRad;
  const float sin_h = sinf(rad);
  const float cos_h = cosf(rad);

  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, scale, &tip_x, &tip_y);

  const float tail = radar::kAircraftTailLenPx * scale;
  const float half = radar::kAircraftTailHalfPx * scale;
  const int base_x = cx - static_cast<int>(lroundf(sin_h * tail));
  const int base_y = cy + static_cast<int>(lroundf(cos_h * tail));
  const int wing_x = static_cast<int>(lroundf(cos_h * half));
  const int wing_y = static_cast<int>(lroundf(sin_h * half));

  s_draw->fillTriangle(tip_x, tip_y, base_x + wing_x, base_y + wing_y,
                       base_x - wing_x, base_y - wing_y, color);
}

/** Helicopter: hub plus two crossed rotor blades, and a short nose tick. */
void drawRotorcraft(int cx, int cy, float heading_deg, uint16_t color) {
  constexpr float kDegToRad = 0.01745329252f;
  s_draw->fillCircle(cx, cy, radar::kRotorRadiusPx, color);
  for (int k = 0; k < 2; ++k) {
    const float rad = (heading_deg + 45.0f + 90.0f * k) * kDegToRad;
    const int dx = static_cast<int>(lroundf(sinf(rad) * radar::kRotorBladePx));
    const int dy = static_cast<int>(lroundf(cosf(rad) * radar::kRotorBladePx));
    s_draw->drawWideLine(cx - dx, cy + dy, cx + dx, cy - dy, 0.8f, color);
  }
  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, 0.9f, &tip_x, &tip_y);
  s_draw->drawWideLine(cx, cy, tip_x, tip_y, 1.0f, color);
}

enum class SymbolKind : uint8_t { kNormal, kLight, kHeavy, kRotor };

SymbolKind symbolFor(const services::adsb::Aircraft& plane) {
  if (!radar::settings().symbols) return SymbolKind::kNormal;
  const char* c = plane.category;
  if (c[0] == 'A' && c[1] == '7') return SymbolKind::kRotor;
  if (c[0] == 'A' && c[1] == '5') return SymbolKind::kHeavy;
  if ((c[0] == 'A' && c[1] == '1') ||
      (c[0] == 'B' && (c[1] == '1' || c[1] == '4' || c[1] == '6'))) {
    return SymbolKind::kLight;  // light, glider, ultralight, drone
  }
  return SymbolKind::kNormal;
}

float symbolScale(SymbolKind kind) {
  switch (kind) {
    case SymbolKind::kLight: return radar::kLightAircraftScale;
    case SymbolKind::kHeavy: return radar::kHeavyAircraftScale;
    default: return 1.0f;
  }
}

void drawAircraftSymbol(int cx, int cy, float heading_deg, uint16_t color,
                        SymbolKind kind) {
  if (kind == SymbolKind::kRotor) {
    drawRotorcraft(cx, cy, heading_deg, color);
  } else {
    drawHeadingTriangle(cx, cy, heading_deg, color, symbolScale(kind));
  }
}

void drawSpeedVector(int cx, int cy, float heading_deg, float track_deg,
                     float gs_knots, uint16_t color, float scale) {
  const int len = speedLineLengthPx(gs_knots);
  if (len <= 0) {
    return;
  }

  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, scale, &tip_x, &tip_y);

  constexpr float kDegToRad = 0.01745329252f;
  const float rad = track_deg * kDegToRad;
  int ex = tip_x + static_cast<int>(lroundf(sinf(rad) * len));
  int ey = tip_y - static_cast<int>(lroundf(cosf(rad) * len));
  clipPointToOuterRing(tip_x, tip_y, &ex, &ey);
  if (ex == tip_x && ey == tip_y) {
    return;
  }
  s_draw->drawWideLine(tip_x, tip_y, ex, ey, radar::kAircraftTrackLineHalfWidth,
                       color);
}

/** Symbol colour: emergency > military > altitude band > default red. */
uint16_t aircraftColor(const services::adsb::Aircraft& plane) {
  if (plane.emergency && radar::settings().emergency) {
    return radar::kColorEmergency;
  }
  if (showAsMilitary(plane)) {
    return radar::kColorMilitary;
  }
  if (!radar::settings().alt_colours || !plane.alt_known) {
    return radar::kColorAircraft;
  }
  for (int i = 0; i < radar::kAltBandCount - 1; ++i) {
    if (plane.alt_ft < radar::kAltBandTopFt[i]) return s_alt_colors[i];
  }
  return s_alt_colors[radar::kAltBandCount - 1];
}

void applyTagStyle() {
  if (s_tag_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_tag_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_tag_gfx);
  }
}

struct TagLine {
  char text[14];
  uint16_t color;
  int8_t arrow;  // +1 climbing, -1 descending, 0 none
};

void drawAircraftTag(int x, int y, const services::adsb::Aircraft& plane,
                     bool focused) {
  initTagLabelMetrics();
  applyTagStyle();

  // Build the lines first so the block can be measured and placed.
  TagLine lines[6];
  int count = 0;
  auto add = [&](const char* text, uint16_t color) {
    if (text[0] == '\0' || count >= 6) return;
    strncpy(lines[count].text, text, sizeof(lines[count].text) - 1);
    lines[count].text[sizeof(lines[count].text) - 1] = '\0';
    lines[count].color = color;
    lines[count].arrow = 0;
    ++count;
  };

  const bool emergency = plane.emergency && radar::settings().emergency;
  add(plane.callsign, emergency          ? radar::kColorEmergency
                      : isWatched(plane)     ? radar::kColorWatch
                      : showAsMilitary(plane) ? radar::kColorMilitary
                                              : radar::kColorLabel);
  if (radar::showRoutes() && plane.has_flight) {
    char route[12] = "";
    services::routes::cachedRoute(plane.callsign, route, sizeof(route));
    add(route, radar::kColorRoute);
  }
  add(plane.type, radar::kColorTagType);
  add(plane.alt, radar::kColorTagAltitude);
  if (plane.alt[0] != '\0' && radar::settings().climb_arrows &&
      plane.rate_known && std::abs(plane.baro_rate) >= 300) {
    lines[count - 1].arrow = plane.baro_rate > 0 ? 1 : -1;
  }
  if (focused && plane.gs_knots > 0.0f) {
    char speed[12];
    snprintf(speed, sizeof(speed), "%d kt",
             static_cast<int>(lroundf(plane.gs_knots)));
    add(speed, radar::kColorFocus);
  }
  if (emergency && plane.squawk[0] != '\0') {
    char sq[12];
    snprintf(sq, sizeof(sq), "SQ %s", plane.squawk);
    add(sq, radar::kColorEmergency);
  }
  if (count == 0) return;

  const int line_h = s_draw->fontHeight();
  int block_w = 0;
  constexpr int kArrowW = 9;  // arrow + gap
  for (int i = 0; i < count; ++i) {
    const int w = static_cast<int>(s_draw->textWidth(lines[i].text)) +
                  (lines[i].arrow != 0 ? kArrowW : 0);
    block_w = std::max(block_w, w);
  }
  const int block_h = line_h * count;
  int ly = y - block_h / 2;

  const int symbol_half =
      radar::kAircraftNoseLenPx + radar::kAircraftTailHalfPx;
  // West (left): tag toward center on the right; east (right): tag on the left.
  const bool tag_on_right = x < radar::kCenterX;
  int anchor_x = 0;
  if (tag_on_right) {
    anchor_x = x + symbol_half + radar::kAircraftLabelGapPx;
    anchor_x = std::min(anchor_x, radar::kSize - block_w - 1);
    s_draw->setTextDatum(textdatum_t::top_left);
  } else {
    anchor_x = x - symbol_half - radar::kAircraftLabelGapPx;
    anchor_x = std::max(anchor_x, block_w + 1);
    s_draw->setTextDatum(textdatum_t::top_right);
  }
  ly = std::max(1, std::min(ly, radar::kSize - block_h - 1));

  for (int i = 0; i < count; ++i) {
    s_draw->setTextColor(lines[i].color, radar::kColorBackground);
    s_draw->drawString(lines[i].text, anchor_x, ly);
    if (lines[i].arrow != 0) {
      // Small up/down triangle on the outer side of the text.
      const int tw = s_draw->textWidth(lines[i].text);
      const int ax = tag_on_right ? anchor_x + tw + 2 : anchor_x - tw - kArrowW;
      const int my = ly + line_h / 2;
      if (lines[i].arrow > 0) {
        s_draw->fillTriangle(ax + 3, my - 4, ax, my + 3, ax + 6, my + 3,
                             radar::kColorRoute);
      } else {
        s_draw->fillTriangle(ax + 3, my + 4, ax, my - 3, ax + 6, my - 3,
                             s_alt_colors[0]);
      }
    }
    ly += line_h;
  }
}

struct AircraftDrawItem {
  size_t index = 0;
  int x = 0;
  int y = 0;
  int dist_sq = 0;
};

struct BeyondDotDrawItem {
  int x = 0;
  int y = 0;
  int dist_sq = 0;
  uint16_t color = 0;
};

// --- "First seen" tracking for alerts (military, emergency, overhead) ---
constexpr size_t kSeenSlots = 16;
constexpr unsigned long kSeenForgetMs = 10UL * 60UL * 1000UL;

struct SeenList {
  char hex[kSeenSlots][7] = {};
  unsigned long last_ms[kSeenSlots] = {};

  /** Record an aircraft; returns true the first time it's seen. */
  bool note(const char* id) {
    if (id[0] == '\0') return false;
    const unsigned long now = millis();
    size_t free_slot = kSeenSlots;
    for (size_t i = 0; i < kSeenSlots; ++i) {
      if (hex[i][0] != '\0' && now - last_ms[i] > kSeenForgetMs) {
        hex[i][0] = '\0';  // gone for a while: forget it
      }
      if (hex[i][0] != '\0' && strncmp(hex[i], id, 7) == 0) {
        last_ms[i] = now;
        return false;
      }
      if (hex[i][0] == '\0' && free_slot == kSeenSlots) free_slot = i;
    }
    if (free_slot == kSeenSlots) {
      free_slot = 0;  // full: replace the stalest entry
      for (size_t i = 1; i < kSeenSlots; ++i) {
        if (last_ms[i] < last_ms[free_slot]) free_slot = i;
      }
    }
    strncpy(hex[free_slot], id, 6);
    hex[free_slot][6] = '\0';
    last_ms[free_slot] = now;
    return true;
  }
};

SeenList s_mil_seen;
SeenList s_emergency_seen;
SeenList s_overhead_seen;
SeenList s_watch_seen;

// Screen-edge flash: military (aircraft red) or emergency (red, longer).
unsigned long s_edge_flash_until_ms = 0;
uint16_t s_edge_flash_color = 0;

void startEdgeFlash(uint16_t color, unsigned long ms) {
  s_edge_flash_until_ms = millis() + ms;
  s_edge_flash_color = color;
}

void checkAlerts(const services::adsb::Aircraft* planes, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    const services::adsb::Aircraft& p = planes[i];
    if (p.military && s_mil_seen.note(p.hex)) {
      Serial.printf("Military aircraft: %s (%s)\n", p.callsign, p.type);
      if (radar::flashOnMilitary()) {
        startEdgeFlash(radar::kColorAircraft, 4000UL);
      }
    }
    if (isWatched(p) && s_watch_seen.note(p.hex)) {
      Serial.printf("Watchlist: %s (%s %s)\n", p.callsign, p.type, p.reg);
      startEdgeFlash(radar::kColorWatch, 6000UL);
    }
    if (p.emergency && s_emergency_seen.note(p.hex)) {
      Serial.printf("EMERGENCY: %s squawk %s\n", p.callsign, p.squawk);
      if (radar::settings().emergency) {
        startEdgeFlash(radar::kColorEmergency, 15000UL);
      }
    }
  }
}

/** Blinking ring around the screen edge while an alert is active. */
void drawEdgeFlash() {
  if (s_edge_flash_until_ms == 0) return;
  const unsigned long now = millis();
  if (static_cast<long>(now - s_edge_flash_until_ms) >= 0) {
    s_edge_flash_until_ms = 0;
    return;
  }
  if ((now / 250UL) % 2UL != 0) return;  // ~2 Hz blink
  const int r = radar::kCenterX - 1;
  for (int i = 0; i < 4; ++i) {
    s_draw->drawCircle(radar::kCenterX, radar::kCenterY, r - i,
                       s_edge_flash_color);
  }
}

// --- Trails: a few recent positions per aircraft, stored as lat/lon ---
constexpr size_t kTrailSlots = 32;
constexpr size_t kTrailPoints = 10;
constexpr unsigned long kTrailStepMs = 8000;      // one point per ~8 s
constexpr unsigned long kTrailForgetMs = 60000;   // drop after 1 min unseen

struct Trail {
  char hex[7];
  float lat[kTrailPoints];
  float lon[kTrailPoints];
  uint8_t count;
  uint8_t head;  // next write index
  unsigned long last_push_ms;
  unsigned long last_seen_ms;
};
Trail s_trails[kTrailSlots] = {};
unsigned long s_trail_base_ms = 0;

Trail* findTrail(const char* hex, bool create) {
  Trail* free_slot = nullptr;
  Trail* stalest = &s_trails[0];
  for (Trail& t : s_trails) {
    if (t.hex[0] != '\0' && strncmp(t.hex, hex, 7) == 0) return &t;
    if (t.hex[0] == '\0' && free_slot == nullptr) free_slot = &t;
    if (t.last_seen_ms < stalest->last_seen_ms) stalest = &t;
  }
  if (!create) return nullptr;
  Trail* t = free_slot != nullptr ? free_slot : stalest;
  memset(t, 0, sizeof(*t));
  strncpy(t->hex, hex, 6);
  return t;
}

/** Called each frame; only records when a new fetch has landed. */
void updateTrails(const services::adsb::Aircraft* planes, size_t n,
                  unsigned long base_ms) {
  if (base_ms == 0 || base_ms == s_trail_base_ms) return;
  s_trail_base_ms = base_ms;
  const unsigned long now = millis();
  for (size_t i = 0; i < n; ++i) {
    if (planes[i].hex[0] == '\0') continue;
    Trail* t = findTrail(planes[i].hex, true);
    t->last_seen_ms = now;
    if (t->count > 0 && now - t->last_push_ms < kTrailStepMs) continue;
    t->lat[t->head] = planes[i].lat;
    t->lon[t->head] = planes[i].lon;
    t->head = static_cast<uint8_t>((t->head + 1) % kTrailPoints);
    if (t->count < kTrailPoints) ++t->count;
    t->last_push_ms = now;
  }
  for (Trail& t : s_trails) {
    if (t.hex[0] != '\0' && now - t.last_seen_ms > kTrailForgetMs) {
      t.hex[0] = '\0';
    }
  }
}

void drawTrail(const services::adsb::Aircraft& plane, int x, int y) {
  const Trail* t = findTrail(plane.hex, false);
  if (t == nullptr || t->count == 0) return;
  int prev_x = 0;
  int prev_y = 0;
  bool have_prev = false;
  for (uint8_t k = 0; k < t->count; ++k) {
    const size_t idx = (t->head + kTrailPoints - t->count + k) % kTrailPoints;
    int px = 0;
    int py = 0;
    latLonToScreen(t->lat[idx], t->lon[idx], &px, &py);
    const bool inside = isInsideOuterRing(px, py);
    if (have_prev && inside) {
      s_draw->drawLine(prev_x, prev_y, px, py, radar::kColorTrail);
    }
    prev_x = px;
    prev_y = py;
    have_prev = inside;
  }
  if (have_prev) {
    s_draw->drawLine(prev_x, prev_y, x, y, radar::kColorTrail);
  }
}

// --- Focus: brackets on the nearest aircraft, double tap steps outward ---
constexpr unsigned long kFocusHoldMs = 30000;
char s_focus_hex[7] = "";
unsigned long s_focus_until_ms = 0;
// Hex codes inside the rings from the last frame, nearest first.
char s_near_order[services::adsb::kMaxAircraft][7] = {};
size_t s_near_count = 0;

void drawFocusBrackets(int x, int y) {
  const int h = radar::kFocusBoxHalfPx;
  const int c = radar::kFocusCornerPx;
  const uint16_t col = radar::kColorFocus;
  for (int sx : {-1, 1}) {
    for (int sy : {-1, 1}) {
      const int cx = x + sx * h;
      const int cy = y + sy * h;
      s_draw->drawFastHLine(sx < 0 ? cx : cx - c + 1, cy, c, col);
      s_draw->drawFastVLine(cx, sy < 0 ? cy : cy - c + 1, c, col);
    }
  }
}

// --- Overhead: pulsing ring at the centre ---
void drawOverheadPulse() {
  const int phase = static_cast<int>((millis() / 50UL) % 24UL);
  const int r = 5 + phase;
  s_draw->drawCircle(radar::kCenterX, radar::kCenterY, r, radar::kColorFocus);
  s_draw->drawCircle(radar::kCenterX, radar::kCenterY, r + 1, radar::kColorFocus);
}

// --- Big crisp text ---
// Drawn with a bitmap font in a small 1-bit sprite, then stamped onto the
// frame. Switching the frame itself to a bitmap font would free the smooth
// font and reload it every frame, which fragments the heap that HTTPS needs.
LGFX_Sprite s_text_sprite;
bool s_text_sprite_ready = false;
constexpr int kTextSpriteW = 220;
constexpr int kTextSpriteH = 46;

void drawCrispText(const char* text, const lgfx::GFXfont* font, uint16_t color,
                   int cx, int cy) {
  if (!s_text_sprite_ready) {
    s_text_sprite.setColorDepth(1);
    if (s_text_sprite.createSprite(kTextSpriteW, kTextSpriteH) == nullptr) {
      return;
    }
    s_text_sprite.createPalette();
    s_text_sprite_ready = true;
  }
  s_text_sprite.setFont(font);
  s_text_sprite.setTextSize(1);
  s_text_sprite.setPaletteColor(0, radar::kColorBackground);
  s_text_sprite.setPaletteColor(1, color);
  s_text_sprite.fillSprite(0);
  s_text_sprite.setTextColor(1);
  s_text_sprite.setTextDatum(textdatum_t::middle_center);
  s_text_sprite.drawString(text, kTextSpriteW / 2, kTextSpriteH / 2);
  s_text_sprite.pushSprite(s_draw, cx - kTextSpriteW / 2, cy - kTextSpriteH / 2,
                           0);
}

int crispTextWidth(const char* text, const lgfx::GFXfont* font) {
  if (!s_text_sprite_ready) return 120;
  s_text_sprite.setFont(font);
  s_text_sprite.setTextSize(1);
  return s_text_sprite.textWidth(text);
}

// --- Idle clock ---
void drawIdleClock() {
  struct tm t;
  if (!services::clock::localTime(&t)) return;
  char hm[8];
  char date[16];
  strftime(hm, sizeof(hm), "%H:%M", &t);
  strftime(date, sizeof(date), "%a %d %b", &t);

  // A native-size bitmap font keeps the digits sharp; scaling the small
  // smooth font up (and the 256-colour frame) made them blurry.
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int w = crispTextWidth(hm, &fonts::FreeSansBold24pt7b);
  s_draw->fillRoundRect(cx - w / 2 - 8, cy - 30, w + 16, 66, 8,
                        radar::kColorBackground);
  drawCrispText(hm, &fonts::FreeSansBold24pt7b, radar::kColorClock, cx, cy - 6);

  initTagLabelMetrics();
  applyTagStyle();
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(date, cx, cy + 18);

  int y = cy + 18 + s_draw->fontHeight() + 1;
  const radar::Settings& opts = radar::settings();
  if (opts.weather) {
    const services::extras::Weather w = services::extras::weather();
    if (w.valid) {
      static const char* const kDir[] = {"N", "NE", "E", "SE",
                                         "S", "SW", "W", "NW"};
      const char* dir = kDir[static_cast<int>((w.wind_dir_deg + 22.5f) / 45.0f) % 8];
      char line[32];
      if (radar::useMiles()) {
        snprintf(line, sizeof(line), "%d\xC2\xB0 %s %d mph",
                 static_cast<int>(lroundf(w.temp_c)), dir,
                 static_cast<int>(lroundf(w.wind_kmh / 1.609f)));
      } else {
        snprintf(line, sizeof(line), "%d\xC2\xB0 %s %d km/h",
                 static_cast<int>(lroundf(w.temp_c)), dir,
                 static_cast<int>(lroundf(w.wind_kmh)));
      }
      const int lw = s_draw->textWidth(line);
      s_draw->fillRect(cx - lw / 2 - 4, y - 1, lw + 8, s_draw->fontHeight() + 2,
                       radar::kColorBackground);
      s_draw->setTextColor(radar::kColorTagAltitude, radar::kColorBackground);
      s_draw->drawString(line, cx, y);
      y += s_draw->fontHeight() + 1;
    }
  }
  if (opts.idle_stats) {
    const services::stats::DayStats d = services::stats::today();
    char line[24];
    snprintf(line, sizeof(line), "%u planes today", static_cast<unsigned>(d.planes));
    const int lw = s_draw->textWidth(line);
    s_draw->fillRect(cx - lw / 2 - 4, y - 1, lw + 8, s_draw->fontHeight() + 2,
                     radar::kColorBackground);
    s_draw->setTextColor(radar::kColorTagType, radar::kColorBackground);
    s_draw->drawString(line, cx, y);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

// --- Radar sweep (cosmetic) ---
void drawSweep() {
  constexpr float kDegToRad = 0.01745329252f;
  constexpr unsigned long kPeriodMs = 4000;
  const float a0 = 360.0f * static_cast<float>(millis() % kPeriodMs) / kPeriodMs;
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int r = radar::kGridOuterRadius - 1;
  // Fading tail behind the leading edge.
  for (int k = 5; k >= 0; --k) {
    const float a = (a0 - k * 4.0f) * kDegToRad;
    const int ex = cx + static_cast<int>(lroundf(sinf(a) * r));
    const int ey = cy - static_cast<int>(lroundf(cosf(a) * r));
    s_draw->drawLine(cx, cy, ex, ey, k == 0 ? radar::kColorSweep : radar::kColorGrid);
  }
}

// --- ISS marker on the rim ---
void drawIss() {
  const services::extras::Iss iss = services::extras::iss();
  if (!iss.valid || !iss.above_horizon) return;
  constexpr float kDegToRad = 0.01745329252f;
  float right = 0.0f;
  float up = 0.0f;
  radar::rotateForFacing(sinf(iss.bearing_deg * kDegToRad),
                         cosf(iss.bearing_deg * kDegToRad), &right, &up);
  const int rim = radar::kGridOuterRadius - 14;
  const int x = radar::kCenterX + static_cast<int>(lroundf(right * rim));
  const int y = radar::kCenterY - static_cast<int>(lroundf(up * rim));
  initTagLabelMetrics();
  applyTagStyle();
  const int w = s_draw->textWidth("ISS") + 6;
  const int h = s_draw->fontHeight() + 2;
  s_draw->fillRoundRect(x - w / 2, y - h / 2, w, h, 3, radar::kColorBackground);
  s_draw->drawRoundRect(x - w / 2, y - h / 2, w, h, 3, radar::kColorLabel);
  s_draw->setTextDatum(textdatum_t::middle_center);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString("ISS", x, y + 1);
  s_draw->setTextDatum(textdatum_t::top_left);
}

// --- Message banner (Home Assistant / web) ---
void drawMessage() {
  char msg[64];
  if (!services::remote::currentMessage(msg, sizeof(msg))) return;
  initTagLabelMetrics();
  applyTagStyle();
  constexpr int kMaxW = 190;
  const int line_h = s_draw->fontHeight();
  // Split into two lines at a space near the middle if it's too wide.
  char line1[64];
  char line2[64] = "";
  strncpy(line1, msg, sizeof(line1));
  if (s_draw->textWidth(msg) > kMaxW) {
    const int len = static_cast<int>(strlen(msg));
    int best = -1;
    for (int i = 0; i < len; ++i) {
      if (msg[i] == ' ' && (best < 0 || abs(i - len / 2) < abs(best - len / 2))) {
        best = i;
      }
    }
    if (best > 0) {
      memcpy(line1, msg, best);
      line1[best] = '\0';
      strncpy(line2, msg + best + 1, sizeof(line2) - 1);
    }
  }
  const int lines = line2[0] != '\0' ? 2 : 1;
  int w = s_draw->textWidth(line1);
  if (lines == 2) w = std::max(w, static_cast<int>(s_draw->textWidth(line2)));
  w = std::min(w, 214);
  const int h = line_h * lines + 10;
  const int top = radar::kCenterY + 34;
  s_draw->fillRoundRect(radar::kCenterX - w / 2 - 8, top, w + 16, h, 8,
                        radar::kColorBackground);
  s_draw->drawRoundRect(radar::kCenterX - w / 2 - 8, top, w + 16, h, 8,
                        radar::kColorFocus);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(line1, radar::kCenterX, top + 5);
  if (lines == 2) s_draw->drawString(line2, radar::kCenterX, top + 5 + line_h);
  s_draw->setTextDatum(textdatum_t::top_left);
}

void sortDrawItemsFarFirst(AircraftDrawItem* items, size_t count) {
  for (size_t i = 1; i < count; ++i) {
    const AircraftDrawItem key = items[i];
    size_t j = i;
    while (j > 0 && items[j - 1].dist_sq < key.dist_sq) {
      items[j] = items[j - 1];
      --j;
    }
    items[j] = key;
  }
}

void sortBeyondDotsFarFirst(BeyondDotDrawItem* items, size_t count) {
  for (size_t i = 1; i < count; ++i) {
    const BeyondDotDrawItem key = items[i];
    size_t j = i;
    while (j > 0 && items[j - 1].dist_sq < key.dist_sq) {
      items[j] = items[j - 1];
      --j;
    }
    items[j] = key;
  }
}

void drawAircraft() {
  initLabelMetrics();
  const radar::Settings& opts = radar::settings();

  // Snapshot under the adsb lock (the fetch may run on another thread).
  services::adsb::Aircraft* planes = services::adsb::loopScratch();
  unsigned long base_ms = 0;
  const size_t n = services::adsb::snapshotAircraft(
      planes, services::adsb::kMaxAircraft, &base_ms);
  checkAlerts(planes, n);
  updateTrails(planes, n, base_ms);

  static AircraftDrawItem items[services::adsb::kMaxAircraft];
  static BeyondDotDrawItem dots[services::adsb::kMaxAircraft];
  size_t draw_count = 0;
  size_t dot_count = 0;
  bool overhead = false;

  for (size_t i = 0; i < n; ++i) {
    // Dead-reckoned position for smooth motion between fetches.
    float lat = 0.0f;
    float lon = 0.0f;
    extrapolatedLatLon(planes[i], base_ms, &lat, &lon);

    float dx_km = 0.0f;
    float dy_km = 0.0f;
    float dist_km = 0.0f;
    offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);

    if (opts.overhead_km > 0 &&
        dist_km <= static_cast<float>(opts.overhead_km)) {
      overhead = true;
      if (s_overhead_seen.note(planes[i].hex)) {
        Serial.printf("Overhead: %s %s\n", planes[i].callsign, planes[i].alt);
      }
    }

    if (isInsideOuterRingKm(dist_km)) {
      int x = 0;
      int y = 0;
      latLonToScreen(lat, lon, &x, &y);
      items[draw_count].index = i;
      items[draw_count].x = x;
      items[draw_count].y = y;
      items[draw_count].dist_sq = distSqFromCenter(x, y);
      ++draw_count;
      continue;
    }

    int dot_x = 0;
    int dot_y = 0;
    if (!beyondRingEdgeDotFromLatLon(lat, lon, &dot_x, &dot_y)) {
      continue;
    }
    dots[dot_count].x = dot_x;
    dots[dot_count].y = dot_y;
    dots[dot_count].dist_sq = distSqFromCenter(dot_x, dot_y);
    dots[dot_count].color = aircraftColor(planes[i]);
    ++dot_count;
  }

  if (opts.sweep) {
    drawSweep();
  }
  if (opts.iss) {
    drawIss();
  }

  sortBeyondDotsFarFirst(dots, dot_count);
  for (size_t d = 0; d < dot_count; ++d) {
    drawBeyondRingDot(dots[d].x, dots[d].y, dots[d].color);
  }

  if (draw_count == 0 && opts.idle_clock) {
    drawIdleClock();
  }
  if (overhead) {
    drawOverheadPulse();
  }

  sortDrawItemsFarFirst(items, draw_count);

  // Remember the nearest-first order for double-tap cycling.
  s_near_count = draw_count;
  for (size_t d = 0; d < draw_count; ++d) {
    const size_t i = items[draw_count - 1 - d].index;
    memcpy(s_near_order[d], planes[i].hex, sizeof(s_near_order[d]));
  }

  // Which aircraft gets the focus brackets: tapped one (for 30 s) or nearest.
  int focus_item = -1;
  if (opts.focus && draw_count > 0) {
    if (s_focus_hex[0] != '\0' &&
        static_cast<long>(millis() - s_focus_until_ms) < 0) {
      for (size_t d = 0; d < draw_count; ++d) {
        if (strncmp(planes[items[d].index].hex, s_focus_hex, 7) == 0) {
          focus_item = static_cast<int>(d);
          break;
        }
      }
    }
    if (focus_item < 0) {
      s_focus_hex[0] = '\0';
      focus_item = static_cast<int>(draw_count - 1);  // sorted far-first
    }
  }

  if (opts.trails) {
    for (size_t d = 0; d < draw_count; ++d) {
      drawTrail(planes[items[d].index], items[d].x, items[d].y);
    }
  }

  const bool blink_on = (millis() / 500UL) % 2UL == 0;
  for (size_t d = 0; d < draw_count; ++d) {
    const size_t i = items[d].index;
    const int x = items[d].x;
    const int y = items[d].y;
    const float nose = radar::screenHeadingDeg(planes[i].nose_deg);
    const float track = radar::screenHeadingDeg(planes[i].track_deg);
    const SymbolKind kind = symbolFor(planes[i]);
    const bool emergency = planes[i].emergency && opts.emergency;
    drawSpeedVector(x, y, nose, track, planes[i].gs_knots,
                    radar::kColorTrackVector, symbolScale(kind));
    if (!emergency || blink_on) {
      drawAircraftSymbol(x, y, nose, aircraftColor(planes[i]), kind);
    }
    if (emergency && blink_on) {
      s_draw->drawCircle(x, y, radar::kMilitaryRingRadiusPx + 2,
                         radar::kColorEmergency);
      s_draw->drawCircle(x, y, radar::kMilitaryRingRadiusPx + 3,
                         radar::kColorEmergency);
    } else if (isWatched(planes[i])) {
      s_draw->drawCircle(x, y, radar::kMilitaryRingRadiusPx,
                         radar::kColorWatch);
      s_draw->drawCircle(x, y, radar::kMilitaryRingRadiusPx + 1,
                         radar::kColorWatch);
    } else if (showAsMilitary(planes[i])) {
      s_draw->drawCircle(x, y, radar::kMilitaryRingRadiusPx,
                         radar::kColorMilitary);
    }
    if (static_cast<int>(d) == focus_item) {
      drawFocusBrackets(x, y);
    }
  }
  for (size_t d = 0; d < draw_count; ++d) {
    const size_t i = items[d].index;
    drawAircraftTag(items[d].x, items[d].y, planes[i],
                    static_cast<int>(d) == focus_item);
  }
}

void applyCardinalStyle() {
  if (s_cardinal_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_cardinal_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_cardinal_gfx);
  }
}

void applyScaleStyle() {
  if (s_scale_use_vlw) {
    displayFontSetSmoothSize(*s_draw, s_scale_vlw_size);
  } else {
    displayFontSetBitmap(*s_draw, s_scale_gfx);
  }
}

void drawCardinalLabel(const char* text, int x, int y, textdatum_t datum) {
  applyCardinalStyle();
  s_draw->setTextDatum(datum);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

void drawScaleLabelWithBackground(const char* text, int x, int y) {
  applyScaleStyle();
  s_draw->setTextDatum(textdatum_t::middle_right);

  const int tw = s_draw->textWidth(text);
  const int th = s_draw->fontHeight();
  constexpr int kPadX = 3;
  constexpr int kPadY = 2;

  const int left = x - tw - kPadX;
  const int top = y - th / 2 - kPadY;

  s_draw->fillRect(left, top, tw + kPadX * 2, th + kPadY * 2,
                   radar::kColorBackground);
  s_draw->setTextColor(radar::kColorGrid, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

void drawGridRing(int cx, int cy, int r, uint16_t color) {
  if (r <= 0) {
    return;
  }
  const int thickness =
      std::max(1, static_cast<int>(radar::kGridStrokeHalfWidth * 2.0f));
  for (int i = 0; i < thickness && r - i > 0; ++i) {
    s_draw->drawCircle(cx, cy, r - i, color);
  }
}

void drawRings(int cx, int cy, int outer_radius) {
  for (int i = 1; i <= radar::kRingCount; ++i) {
    const int r = (outer_radius * i) / radar::kRingCount;
    drawGridRing(cx, cy, r, radar::kColorGrid);
  }
}

void drawCrosshairs(int cx, int cy, int radius, uint16_t color) {
  s_draw->drawWideLine(cx, cy - radius, cx, cy + radius,
                       radar::kGridStrokeHalfWidth, color);
  s_draw->drawWideLine(cx - radius, cy, cx + radius, cy,
                       radar::kGridStrokeHalfWidth, color);
}

void drawCenterDot(int cx, int cy) {
  s_draw->fillSmoothCircle(cx, cy, radar::kCenterDotRadius, radar::kColorCenter);
}

void drawCardinalLabels() {
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int edge = radar::kSize - 1;

  // Top/right/bottom/left labels follow the chosen "top of screen" direction.
  static const char* const kDirs[] = {"N", "E", "S", "W"};
  const uint8_t f = radar::facing();
  drawCardinalLabel(kDirs[f % 4], cx, radar::kCardinalNorthOffsetY,
                    textdatum_t::top_center);
  drawCardinalLabel(kDirs[(f + 2) % 4], cx, edge + radar::kCardinalSouthOffsetY,
                    textdatum_t::bottom_center);
  drawCardinalLabel(kDirs[(f + 3) % 4], 0, cy, textdatum_t::middle_left);
  drawCardinalLabel(kDirs[(f + 1) % 4], edge, cy, textdatum_t::middle_right);
}

int scaleLabelAnchorX(int cx, int outer_radius) {
  return cx + outer_radius - radar::kScaleGapFromOuterRing;
}

void drawScaleLabel(int cx, int cy, int outer_radius) {
  char scale_label[12];
  radar::formatCurrentRing3Label(scale_label, sizeof(scale_label));
  drawScaleLabelWithBackground(scale_label,
                               scaleLabelAnchorX(cx, outer_radius), cy);
}

template <typename Gfx>
void drawStaticGrid(Gfx& gfx) {
  initLabelMetrics();
  const DrawScope scope(gfx);
  displayFontEnsureLoaded(gfx);
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int grid_r = radar::kGridOuterRadius;

  gfx.fillScreen(radar::kColorBackground);
  drawRings(cx, cy, grid_r);
  drawCrosshairs(cx, cy, grid_r, radar::kColorGrid);
  initPalette();
  runway::drawLargeAirportRunways(gfx);
  drawCenterDot(cx, cy);
  drawCardinalLabels();
  drawScaleLabel(cx, cy, grid_r);
  gfx.setTextDatum(textdatum_t::top_left);
}

// --- Detail card: full screen about one aircraft (hold the button) ---
constexpr unsigned long kDetailShowMs = 15000;
char s_detail_hex[7] = "";
unsigned long s_detail_until_ms = 0;

bool detailActive() {
  if (s_detail_hex[0] == '\0') return false;
  if (static_cast<long>(millis() - s_detail_until_ms) >= 0) {
    s_detail_hex[0] = '\0';
    return false;
  }
  return true;
}

void cardLine(const char* text, int y, uint16_t color) {
  if (text[0] == '\0') return;
  s_draw->setTextColor(color, radar::kColorBackground);
  s_draw->drawString(text, radar::kCenterX, y);
}

/** Draws the card into the current target; false if the aircraft is gone. */
bool drawDetailCard() {
  services::adsb::Aircraft* planes = services::adsb::loopScratch();
  unsigned long base_ms = 0;
  const size_t n = services::adsb::snapshotAircraft(
      planes, services::adsb::kMaxAircraft, &base_ms);
  const services::adsb::Aircraft* p = nullptr;
  for (size_t i = 0; i < n; ++i) {
    if (strncmp(planes[i].hex, s_detail_hex, 7) == 0) {
      p = &planes[i];
      break;
    }
  }
  if (p == nullptr) {
    s_detail_hex[0] = '\0';
    return false;
  }

  const int cx = radar::kCenterX;
  s_draw->fillScreen(radar::kColorBackground);
  const uint16_t accent = aircraftColor(*p);
  s_draw->drawCircle(cx, radar::kCenterY, radar::kCenterX - 2, accent);
  s_draw->drawCircle(cx, radar::kCenterY, radar::kCenterX - 3, accent);

  services::routes::RouteDetails rd;
  if (p->has_flight) services::routes::cachedDetails(p->callsign, &rd);
  else memset(&rd, 0, sizeof(rd));

  // Callsign: crisp bitmap font.
  drawCrispText(p->callsign, &fonts::FreeSansBold18pt7b, radar::kColorLabel, cx,
                44);

  initTagLabelMetrics();
  applyTagStyle();
  s_draw->setTextDatum(textdatum_t::top_center);
  const int lh = s_draw->fontHeight() + 3;
  int y = 66;

  cardLine(rd.airline, y, radar::kColorTagType);
  y += lh;
  if (rd.route[0] != '\0') {
    char spaced[24];
    const char* gt = strchr(rd.route, '>');
    if (gt != nullptr) {
      snprintf(spaced, sizeof(spaced), "%.*s  >  %s",
               static_cast<int>(gt - rd.route), rd.route, gt + 1);
    } else {
      snprintf(spaced, sizeof(spaced), "%s", rd.route);
    }
    cardLine(spaced, y, radar::kColorRoute);
    y += lh;
    if (rd.from_city[0] != '\0' && rd.to_city[0] != '\0') {
      char cities[40];
      snprintf(cities, sizeof(cities), "%.13s > %.13s", rd.from_city, rd.to_city);
      cardLine(cities, y, radar::kColorLabel);
      y += lh;
    }
  }
  y += 2;
  cardLine(p->desc[0] != '\0' ? p->desc : p->type, y, radar::kColorTagType);
  y += lh;
  char reg[24];
  snprintf(reg, sizeof(reg), "%s%s%s", p->reg, p->reg[0] ? "  " : "", p->hex);
  for (char* c = reg; *c; ++c) *c = static_cast<char>(toupper(*c));
  cardLine(reg, y, radar::kColorRunwayLabel);
  y += lh;

  char alt[32] = "";
  if (p->alt_known) {
    if (p->rate_known && abs(p->baro_rate) >= 300) {
      snprintf(alt, sizeof(alt), "%s  %s%d fpm", p->alt,
               p->baro_rate > 0 ? "+" : "", static_cast<int>(p->baro_rate));
    } else {
      snprintf(alt, sizeof(alt), "%s  level", p->alt);
    }
  }
  cardLine(alt, y, radar::kColorTagAltitude);
  y += lh;

  float lat = 0.0f;
  float lon = 0.0f;
  extrapolatedLatLon(*p, base_ms, &lat, &lon);
  float dx = 0.0f;
  float dy = 0.0f;
  float dist = 0.0f;
  offsetKmFromCenter(lat, lon, &dx, &dy, &dist);
  // True bearing for the compass word (offsetKm is screen-rotated).
  const float east = static_cast<float>(lon - services::location::lon()) *
                     cosf(static_cast<float>(services::location::lat()) * kDegToRad);
  const float north = static_cast<float>(lat - services::location::lat());
  float brg = atan2f(east, north) / kDegToRad;
  if (brg < 0.0f) brg += 360.0f;
  static const char* const kDir[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
  char spd[40];
  const bool miles = radar::useMiles();
  snprintf(spd, sizeof(spd), "%d kt   %.1f %s %s",
           static_cast<int>(lroundf(p->gs_knots)),
           miles ? dist / 1.609344f : dist, miles ? "mi" : "km",
           kDir[static_cast<int>((brg + 22.5f) / 45.0f) % 8]);
  cardLine(spd, y, radar::kColorFocus);
  y += lh;

  if (p->emergency) {
    char sq[16];
    snprintf(sq, sizeof(sq), "SQUAWK %s", p->squawk);
    cardLine(sq, y, radar::kColorEmergency);
  } else if (p->military) {
    cardLine("MILITARY", y, radar::kColorMilitary);
  } else if (isWatched(*p)) {
    cardLine("WATCHLIST", y, radar::kColorWatch);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
  return true;
}

bool ensureFrameSprite() {
  if (s_frame_ready) {
    return true;
  }
  s_frame.setColorDepth(lgfx::color_depth_t::rgb332_1Byte);
  if (!s_frame.createSprite(radar::kSize, radar::kSize)) {
    Serial.println("radar: frame sprite alloc failed");
    return false;
  }
  s_frame_ready = true;
  return true;
}

// Double-buffered frame: composite the grid AND aircraft into the off-screen
// sprite, then blit it to the panel in a single pushSprite. Because the panel
// is updated in one pass, labels never show an erase/redraw gap — no flicker.
void renderFrame() {
  if (detailActive()) {
    bool drawn = false;
    {
      const DrawScope scope(s_frame);
      displayFontEnsureLoaded(s_frame);
      drawn = drawDetailCard();
    }
    if (drawn) {
      s_frame.pushSprite(0, 0);
      return;
    }
  }
  drawStaticGrid(s_frame);  // opens its own DrawScope(s_frame)
  {
    const DrawScope scope(s_frame);
    drawAircraft();
    drawEdgeFlash();
    drawMessage();
  }
  s_frame.pushSprite(0, 0);
  tft.setTextDatum(textdatum_t::top_left);
}

}  // namespace

void radarDisplayDraw() {
  initPalette();
  initLabelMetrics();

  if (ensureFrameSprite()) {
    renderFrame();
    return;
  }

  // Fallback when the sprite can't be allocated: draw straight to the panel.
  const DrawScope scope(tft);
  drawStaticGrid(tft);
  drawAircraft();
  drawEdgeFlash();
  tft.setTextDatum(textdatum_t::top_left);
}

void radarDisplayRefreshAircraft() {
  initPalette();

  if (ensureFrameSprite()) {
    renderFrame();
    return;
  }

  radarDisplayDraw();
}

void radarDisplayCycleFocus() {
  if (s_near_count == 0) return;
  size_t next = 0;
  if (s_focus_hex[0] != '\0') {
    for (size_t k = 0; k < s_near_count; ++k) {
      if (strncmp(s_near_order[k], s_focus_hex, 7) == 0) {
        next = (k + 1) % s_near_count;
        break;
      }
    }
  } else if (s_near_count > 1) {
    next = 1;  // brackets already show the nearest: step to the 2nd
  }
  memcpy(s_focus_hex, s_near_order[next], sizeof(s_focus_hex));
  s_focus_until_ms = millis() + kFocusHoldMs;
  Serial.printf("Focus: %s (%u of %u)\n", s_focus_hex,
                static_cast<unsigned>(next + 1),
                static_cast<unsigned>(s_near_count));
}

bool radarDisplayShowDetail() {
  const char* hex = nullptr;
  if (s_focus_hex[0] != '\0' && static_cast<long>(millis() - s_focus_until_ms) < 0) {
    hex = s_focus_hex;
  } else if (s_near_count > 0) {
    hex = s_near_order[0];
  }
  if (hex == nullptr) return false;
  memcpy(s_detail_hex, hex, sizeof(s_detail_hex));
  s_detail_until_ms = millis() + kDetailShowMs;
  // Keep the brackets on the same aircraft once the card closes.
  memcpy(s_focus_hex, hex, sizeof(s_focus_hex));
  s_focus_until_ms = millis() + kDetailShowMs + kFocusHoldMs;
  return true;
}

bool radarDisplayDetailActive() { return detailActive(); }

void radarDisplayCloseDetail() { s_detail_hex[0] = '\0'; }

void radarDisplaySleep() {
  tft.fillScreen(TFT_BLACK);
  tft.sleep();
}

void radarDisplayWake() { tft.wakeup(); }

}  // namespace ui
