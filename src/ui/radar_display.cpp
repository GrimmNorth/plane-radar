#include "ui/radar_display.h"

#include <Arduino.h>
#include <lgfx/v1/lgfx_fonts.hpp>

#include <algorithm>
#include <climits>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "config.h"
#include "data/aircraft_types.h"
#include "data/airline_colors.h"
#include "data/land_mask.h"
#include "hardware/display.h"
#include "hardware/display_font.h"
#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/remote.h"
#include "services/sky_stats.h"
#include "services/radar_location.h"
#include "services/route_lookup.h"
#include "ui/country_flags.h"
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

// --- Strip drawing ---
// A whole frame needs a lot of memory in one piece (58 KB on the S, 127 KB on
// the L), which secure connections and the web server also need. Instead the
// frame is drawn into a 120-row strip, once per strip, and each strip is sent
// to the screen in turn: 2 strips (29 KB) on the S, 3 (43 KB) on the L. To the drawing code the canvas looks
// like a full 360x360 sprite: this panel shifts every write by the strip's
// top row and drops anything outside the strip, so nothing else changes.
class StripPanel : public lgfx::Panel_Sprite {
 public:
  void setLayout(int logical_h, int rows) {
    logical_h_ = logical_h;
    rows_ = rows;
  }
  void setTop(int top) { top_ = top; }

  void setRotation(uint_fast8_t) override {
    Panel_Sprite::setRotation(0);
    _height = logical_h_;  // full height for clipping; buffer holds rows_
    _ye = logical_h_ - 1;
  }
  void drawPixelPreclipped(uint_fast16_t x, uint_fast16_t y,
                           uint32_t raw) override {
    const int ly = static_cast<int>(y) - top_;
    if (ly < 0 || ly >= rows_) return;
    Panel_Sprite::drawPixelPreclipped(x, ly, raw);
  }
  void writeFillRectPreclipped(uint_fast16_t x, uint_fast16_t y,
                               uint_fast16_t w, uint_fast16_t h,
                               uint32_t raw) override {
    int ly = 0, lh = 0, skip = 0;
    if (!clip(y, h, &ly, &lh, &skip)) return;
    Panel_Sprite::writeFillRectPreclipped(x, ly, w, lh, raw);
  }
  void writeImage(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w,
                  uint_fast16_t h, lgfx::pixelcopy_t* param,
                  bool dma) override {
    int ly = 0, lh = 0, skip = 0;
    if (!clip(y, h, &ly, &lh, &skip)) return;
    param->src_y += skip;  // start that many source rows further down
    Panel_Sprite::writeImage(x, ly, w, lh, param, dma);
  }
  void writeImageARGB(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w,
                      uint_fast16_t h, lgfx::pixelcopy_t* param) override {
    int ly = 0, lh = 0, skip = 0;
    if (!clip(y, h, &ly, &lh, &skip)) return;
    param->src_y += skip;
    Panel_Sprite::writeImageARGB(x, ly, w, lh, param);
  }
  void writeFillRectAlphaPreclipped(uint_fast16_t x, uint_fast16_t y,
                                    uint_fast16_t w, uint_fast16_t h,
                                    uint32_t argb) override {
    // Blends via readRect/writeImage (below) in full-frame coordinates; skip
    // the rows outside this strip first.
    const int top = std::max(static_cast<int>(y), top_);
    const int bottom = std::min(static_cast<int>(y + h), top_ + rows_);
    if (bottom <= top) return;
    Panel_Sprite::writeFillRectAlphaPreclipped(x, top, w, bottom - top, argb);
  }
  void readRect(uint_fast16_t x, uint_fast16_t y, uint_fast16_t w,
                uint_fast16_t h, void* dst, lgfx::pixelcopy_t* param) override {
    // Row by row: rows outside the strip read as black (anything drawn
    // there is dropped anyway).
    const int bytes = param->no_convert ? (_write_bits >> 3)
                                        : (param->dst_bits >> 3);
    auto* d = static_cast<uint8_t*>(dst);
    for (uint_fast16_t r = 0; r < h; ++r) {
      const int ly = static_cast<int>(y + r) - top_;
      uint8_t* row = d + static_cast<size_t>(r) * w * bytes;
      if (ly >= 0 && ly < rows_) {
        Panel_Sprite::readRect(x, ly, w, 1, row, param);
      } else {
        memset(row, 0, static_cast<size_t>(w) * bytes);
      }
    }
  }
  // Not used by the radar's drawing; ignored rather than drawn wrongly.
  void setWindow(uint_fast16_t, uint_fast16_t, uint_fast16_t,
                 uint_fast16_t) override {}
  void writeBlock(uint32_t, uint32_t) override {}
  void writePixels(lgfx::pixelcopy_t*, uint32_t, bool) override {}
  void copyRect(uint_fast16_t, uint_fast16_t, uint_fast16_t, uint_fast16_t,
                uint_fast16_t, uint_fast16_t) override {}

 private:
  bool clip(uint_fast16_t y, uint_fast16_t h, int* ly, int* lh, int* skip) const {
    int top = static_cast<int>(y) - top_;
    int bottom = top + static_cast<int>(h);
    if (bottom <= 0 || top >= rows_) return false;
    *skip = top < 0 ? -top : 0;
    top = std::max(top, 0);
    bottom = std::min(bottom, rows_);
    *ly = top;
    *lh = bottom - top;
    return true;
  }

  int logical_h_ = 0;
  int rows_ = 0;
  int top_ = 0;
};

/** An 8-bit sprite that draws through a StripPanel. */
class StripCanvas : public LGFX_Sprite {
 public:
  explicit StripCanvas(lgfx::LovyanGFX* parent) : LGFX_Sprite(parent) {}

  bool create(int w, int logical_h, int rows) {
    setColorDepth(lgfx::color_depth_t::rgb332_1Byte);
    if (createSprite(w, rows) == nullptr) return false;
    strip_.setColorDepth(lgfx::color_depth_t::rgb332_1Byte);
    strip_.setLayout(logical_h, rows);
    strip_.setBuffer(getBuffer(), w, rows, getColorConverter());
    _panel = &strip_;
    setRotation(0);  // logical size, clip and scroll areas from the strip
    rows_ = rows;
    return true;
  }
  void setTop(int top) {
    top_ = top;
    strip_.setTop(top);
  }
  int rows() const { return rows_; }
  int top() const { return top_; }
  /** Send the current strip to the screen at its place (moved by dx, dy). */
  void pushStrip(int dx, int dy) {
    tft.pushImage(dx, top_ + dy, config::kDisplayWidth, rows_,
                  static_cast<const lgfx::rgb332_t*>(getBuffer()));
  }

 private:
  StripPanel strip_;
  int rows_ = 0;
  int top_ = 0;
};

// Rows per drawing strip (one byte per pixel). The L's strips are shorter, so
// its frame buffer is 32 KB instead of 43 KB: that leaves the memory block a
// secure connection needs (about 40 KB) free, at the cost of one more pass.
constexpr int kStripRows = config::kBoardL ? 90 : 120;
StripCanvas s_frame(&tft);
bool s_frame_ready = false;
// The frame is drawn in passes (one per strip); aircraft are
// snapshotted, alerts checked and trails updated only on the first pass so
// every strip shows the same moment.
bool s_first_pass = true;
// The moment this frame started. Animation (sweep, pulse) is drawn from this,
// not from millis() per strip, so every strip shows the same instant.
unsigned long s_frame_ms = 0;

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
  float hi = 3.0f;  // room for the largest text size on the L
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
  static uint8_t scale_used = 0;
  if (s_label_metrics_ready && scale_used == radar::settings().text_scale) {
    return;
  }
  scale_used = radar::settings().text_scale;

  const int cardinal_target = radar::scaledTextPx(radar::kCardinalLabelHeightPx);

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
  static uint8_t scale_used = 0;
  if (s_tag_label_metrics_ready && scale_used == radar::settings().text_scale) {
    return;
  }
  scale_used = radar::settings().text_scale;

  const int target = radar::scaledTextPx(radar::kAircraftTagLabelHeightPx);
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
  return config::kSwapRedBlue ? tft.color565(b, g, r) : tft.color565(r, g, b);
}

uint16_t s_alt_colors[radar::kAltBandCount] = {};

// Altitude colours for the night (red) scheme, low to high.
constexpr uint8_t kRedAltBandRgb[radar::kAltBandCount][3] = {
    {255, 110, 90}, {235, 80, 70}, {210, 60, 60},
    {255, 150, 130}, {190, 90, 90}, {255, 190, 180},
};

void initPalette() {
  config::applyScheme(radar::settings().scheme);  // cheap when nothing changed
  const config::UiScheme& sc = config::scheme();
  radar::kColorBackground = config::kUiBg;
  radar::kColorGrid = config::kUiLine;
  radar::kColorLabel = config::kUiText;
  radar::kColorCenter = tft.color565(255, 255, 255);
  // GC9A01 BGR panel: swap R/B in color565 so logical red renders red on screen.
  if (config::kSwapRedBlue) {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftB, radar::kAircraftG, radar::kAircraftR);
  } else {
    radar::kColorAircraft =
        tft.color565(radar::kAircraftR, radar::kAircraftG, radar::kAircraftB);
  }
  radar::kColorTrackVector = config::kUiDim;  // same as the range label
  radar::kColorTagType = tft.color565(sc.tag_type.r, sc.tag_type.g, sc.tag_type.b);
  radar::kColorTagAltitude = tft.color565(sc.tag_alt.r, sc.tag_alt.g, sc.tag_alt.b);
  radar::kColorRunway = tft.color565(sc.runway.r, sc.runway.g, sc.runway.b);
  radar::kColorRunwayLabel =
      tft.color565(sc.runway_label.r, sc.runway_label.g, sc.runway_label.b);
  // Military is lime, watchlist pink, emergency red.
  radar::kColorMilitary = panelColor(180, 255, 60);
  radar::kColorRoute = config::kUiRing;
  radar::kColorTrail = panelColor(sc.trail.r, sc.trail.g, sc.trail.b);
  radar::kColorFocus = panelColor(radar::kFocusR, radar::kFocusG, radar::kFocusB);
  radar::kColorEmergency = panelColor(255, 64, 64);
  radar::kColorClock = config::kUiText;
  radar::kColorWatch = panelColor(255, 79, 216);
  radar::kColorSweep = panelColor(sc.accent.r, sc.accent.g, sc.accent.b);
  for (int i = 0; i < radar::kAltBandCount; ++i) {
    const uint8_t* rgb = sc.red_bands ? kRedAltBandRgb[i] : radar::kAltBandRgb[i];
    s_alt_colors[i] = panelColor(rgb[0], rgb[1], rgb[2]);
  }
}

constexpr float kKmPerDeg = 111.0f;
constexpr float kDegToRad = 3.14159265f / 180.0f;

void offsetKmFromCenter(float lat, float lon, float* dx_km, float* dy_km,
                        float* dist_km) {
  // Longitude degrees shrink toward the poles; scale by cos(latitude) so
  // east-west distance isn't overstated away from the equator.
  const float east_km = static_cast<float>(lon - services::location::lon()) *
                        kKmPerDeg * services::location::cosLat();
  const float north_km =
      static_cast<float>(lat - services::location::lat()) * kKmPerDeg;
  // Screen-space offset (right/up) for the chosen "top of screen" direction.
  radar::rotateForFacing(east_km, north_km, dx_km, dy_km);
  *dist_km = sqrtf(east_km * east_km + north_km * north_km);
}

/** Longest stretch the turn estimate is trusted for (s): a fetch comes every
 *  few seconds, and a turn seldom holds longer than that. */
constexpr float kMaxTurnSeconds = 10.0f;
/** Never turn the prediction by more than this (degrees). */
constexpr float kMaxTurnDeg = 90.0f;

/** Seconds since the fix was measured = time since fetch + the fix's own age. */
float secondsSinceFix(const services::adsb::Aircraft& plane,
                      unsigned long base_ms) {
  return static_cast<float>((millis() - base_ms) + plane.pos_age_ms) / 1000.0f;
}

/** How far the plane has turned since its fix (degrees, + = right), assuming
 *  it keeps turning at the rate seen between the last two fetches. */
float predictedTurnDeg(const services::adsb::Aircraft& plane,
                       unsigned long base_ms) {
  if (plane.turn_q == 0 || base_ms == 0) return 0.0f;
  const float rate = static_cast<float>(plane.turn_q) * services::adsb::kTurnStepDps;
  float t = secondsSinceFix(plane, base_ms);
  if (t > kMaxTurnSeconds) t = kMaxTurnSeconds;
  float turned = rate * t;
  if (turned > kMaxTurnDeg) turned = kMaxTurnDeg;
  if (turned < -kMaxTurnDeg) turned = -kMaxTurnDeg;
  return turned;
}

/**
 * Dead-reckon an aircraft's position from its last-fetched fix along its ground
 * track, so it moves smoothly between ADS-B updates. A plane that was turning
 * between the last two fetches keeps turning (an arc), then flies straight on
 * its new heading if it has been a while. Uses the same flat projection as
 * offsetKmFromCenter() (111 km per degree, longitude scaled by cos(latitude)),
 * so it round-trips exactly.
 */
void extrapolatedLatLon(const services::adsb::Aircraft& plane,
                        unsigned long base_ms, float* lat, float* lon) {
  *lat = plane.lat;
  *lon = plane.lon;
  if (base_ms == 0 || plane.gs_knots <= 0.0f) {
    return;
  }
  const float elapsed_s = secondsSinceFix(plane, base_ms);
  const float speed_kms = plane.gs_knots * 1.852f / 3600.0f;  // knots -> km/s
  if (elapsed_s <= 0.0f) {
    return;
  }
  constexpr float kDegToRad = 0.01745329252f;
  const float rad0 = plane.track_deg * kDegToRad;  // track: 0 = N, 90 = E
  float east_km = 0.0f;
  float north_km = 0.0f;
  float rad1 = rad0;
  float straight_s = elapsed_s;
  if (plane.turn_q != 0) {
    // Constant speed and turn rate: the path is an arc. With w the turn rate
    // in rad/s, east = (v/w)(cos a0 - cos a1), north = (v/w)(sin a1 - sin a0).
    const float turned_deg = predictedTurnDeg(plane, base_ms);
    const float rate_dps = static_cast<float>(plane.turn_q) * services::adsb::kTurnStepDps;
    const float arc_s = turned_deg / rate_dps;  // time spent turning (s)
    const float w = rate_dps * kDegToRad;
    rad1 = rad0 + turned_deg * kDegToRad;
    east_km = (speed_kms / w) * (cosf(rad0) - cosf(rad1));
    north_km = (speed_kms / w) * (sinf(rad1) - sinf(rad0));
    straight_s = elapsed_s - arc_s;
  }
  east_km += speed_kms * straight_s * sinf(rad1);
  north_km += speed_kms * straight_s * cosf(rad1);
  *lat = plane.lat + north_km / kKmPerDeg;
  // A degree of longitude is shorter away from the equator (cos(latitude)),
  // matching offsetKmFromCenter(); without it east-west motion ran slow and
  // planes jumped forward at each fetch.
  *lon = plane.lon + east_km / (kKmPerDeg * services::location::cosLat());
}

float innerRingMaxKm() {
  const float outer_km = radar::rangeCurrent().outer_km;
  return outer_km * (static_cast<float>(radar::kGridOuterRadius -
                                       radar::kAircraftInsideRingInsetPx) /
                     static_cast<float>(radar::kGridOuterRadius));
}

/** Screen position for a right/up offset already worked out in km. */
void kmToScreen(float dx_km, float dy_km, int* out_x, int* out_y) {
  const float px_per_km = static_cast<float>(radar::kGridOuterRadius) /
                          radar::rangeCurrent().outer_km;
  *out_x = radar::kCenterX + static_cast<int>(lroundf(dx_km * px_per_km));
  *out_y = radar::kCenterY - static_cast<int>(lroundf(dy_km * px_per_km));
}

void latLonToScreen(float lat, float lon, int* out_x, int* out_y) {
  float dx_km = 0.0f;
  float dy_km = 0.0f;
  float dist_km = 0.0f;
  offsetKmFromCenter(lat, lon, &dx_km, &dy_km, &dist_km);
  kmToScreen(dx_km, dy_km, out_x, out_y);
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

/** Rim dot on the screen edge in the aircraft's direction (any distance). */
bool beyondRingEdgeDot(float dx_km, float dy_km, float dist_km, int* out_x,
                       int* out_y) {
  if (dist_km < 0.01f || isInsideOuterRingKm(dist_km)) {
    return false;
  }
  // Unit vector instead of atan2 + sin + cos: same point, no trig.
  const float rim_r = static_cast<float>(radar::kCenterX -
                                         radar::kBeyondRingScreenMarginPx);
  const float k = rim_r / dist_km;
  *out_x = radar::kCenterX + static_cast<int>(lroundf(dx_km * k));
  *out_y = radar::kCenterY - static_cast<int>(lroundf(dy_km * k));
  return true;
}

void drawBeyondRingDot(int x, int y, uint16_t color) {
  s_draw->fillSmoothCircle(x, y, radar::kBeyondRingDotRadiusPx, color);
}

bool isWatched(const services::adsb::Aircraft& plane) {
  return plane.watched;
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
    s_draw->drawWideLine(cx - dx, cy + dy, cx + dx, cy - dy, radar::pxf(0.8f),
                         color);
  }
  int tip_x = 0;
  int tip_y = 0;
  noseTip(cx, cy, heading_deg, 0.9f, &tip_x, &tip_y);
  s_draw->drawWideLine(cx, cy, tip_x, tip_y, radar::pxf(1.0f), color);
}

// Arrow styles first, then the plane shapes (kAirliner and later).
enum class SymbolKind : uint8_t {
  kNormal, kLight, kHeavy, kRotor,
  kAirliner, kWidebody, kFourEngine, kTurboprop, kSmallJet, kLightProp, kFast,
  kGlider,
};

// --- Plane shapes: a few convex polygons per type, nose up, in units of about
// a pixel on the 240 px screen. Right half only where `mirror` is set. ---
struct IconPoly {
  uint8_t n;
  bool mirror;
  float p[6][2];
};
struct IconDef {
  const IconPoly* polys;
  uint8_t count;
  float nose;   // distance from the centre to the nose tip, in the same units
  float scale;  // relative size
};

constexpr IconPoly kAirlinerPolys[] = {
    {6, false, {{0, -9}, {1.4f, -6.5f}, {1.4f, 6.5f}, {0, 9}, {-1.4f, 6.5f}, {-1.4f, -6.5f}}},
    {4, true, {{1, -1.5f}, {9, 3.5f}, {9, 5.2f}, {1, 3.2f}}},
    {4, true, {{1, 6.2f}, {4.2f, 9.2f}, {4.2f, 10.4f}, {1, 8.6f}}},
};
constexpr IconPoly kFourEnginePolys[] = {
    {6, false, {{0, -10.5f}, {1.6f, -7.5f}, {1.6f, 7.5f}, {0, 10.5f}, {-1.6f, 7.5f}, {-1.6f, -7.5f}}},
    {4, true, {{1, -2.5f}, {10.5f, 4}, {10.5f, 5.8f}, {1, 3.6f}}},
    {4, true, {{1, 7}, {4.4f, 10}, {4.4f, 11.2f}, {1, 9.4f}}},
    {4, true, {{4.2f, 0.3f}, {5.4f, 0.3f}, {5.4f, 2.6f}, {4.2f, 2.6f}}},
    {4, true, {{7.6f, 2.2f}, {8.8f, 2.2f}, {8.8f, 4.5f}, {7.6f, 4.5f}}},
};
constexpr IconPoly kTurbopropPolys[] = {
    {6, false, {{0, -8}, {1.3f, -6}, {1.3f, 6}, {0, 8.5f}, {-1.3f, 6}, {-1.3f, -6}}},
    {4, true, {{1, -2.2f}, {10, -2.2f}, {10, -0.2f}, {1, 0.6f}}},
    {4, true, {{4.6f, -4}, {5.8f, -4}, {5.8f, -1.5f}, {4.6f, -1.5f}}},
    {4, true, {{1, 5.6f}, {4, 5.8f}, {4, 7.2f}, {1, 7.2f}}},
};
constexpr IconPoly kSmallJetPolys[] = {
    {6, false, {{0, -8}, {1.2f, -5.5f}, {1.2f, 6}, {0, 8.5f}, {-1.2f, 6}, {-1.2f, -5.5f}}},
    {4, true, {{1, 0}, {7, 4.6f}, {7, 5.8f}, {1, 3.4f}}},
    {4, true, {{1, 5.8f}, {3.2f, 7.8f}, {3.2f, 8.8f}, {1, 7.8f}}},
};
constexpr IconPoly kLightPropPolys[] = {
    {6, false, {{0, -6}, {1.3f, -4}, {1.1f, 5}, {0, 7}, {-1.1f, 5}, {-1.3f, -4}}},
    {4, true, {{1, -3}, {9, -3}, {9, -0.8f}, {1, 0.6f}}},
    {4, true, {{1, 5}, {3.6f, 5.4f}, {3.6f, 6.8f}, {1, 6.6f}}},
};
constexpr IconPoly kFastPolys[] = {
    {6, false, {{0, -10}, {1.1f, -6}, {1.4f, 5}, {0, 8}, {-1.4f, 5}, {-1.1f, -6}}},
    {4, true, {{1, -1}, {7, 6.5f}, {7, 7.5f}, {1.3f, 6}}},
    {4, true, {{1, 5.5f}, {3, 7.8f}, {3, 8.6f}, {1, 7.8f}}},
};
constexpr IconPoly kGliderPolys[] = {
    {6, false, {{0, -5}, {0.9f, -3}, {0.9f, 6}, {0, 7}, {-0.9f, 6}, {-0.9f, -3}}},
    {4, true, {{1, -2}, {12, -1.4f}, {12, 0.3f}, {1, 0.8f}}},
    {4, true, {{0.8f, 5.6f}, {3.4f, 5.8f}, {3.4f, 6.8f}, {0.8f, 6.8f}}},
};

#define PR_ICON(arr, nose, scale) {arr, sizeof(arr) / sizeof(arr[0]), nose, scale}
// Index = SymbolKind - kAirliner. Overall size 0.8 is applied when drawing.
constexpr IconDef kIcons[] = {
    PR_ICON(kAirlinerPolys, 9.0f, 1.0f),    // kAirliner
    PR_ICON(kAirlinerPolys, 9.0f, 1.25f),   // kWidebody
    PR_ICON(kFourEnginePolys, 10.5f, 1.0f), // kFourEngine
    PR_ICON(kTurbopropPolys, 8.0f, 1.0f),   // kTurboprop
    PR_ICON(kSmallJetPolys, 8.0f, 1.0f),    // kSmallJet
    PR_ICON(kLightPropPolys, 6.0f, 0.8f),   // kLightProp
    PR_ICON(kFastPolys, 10.0f, 1.0f),       // kFast
    PR_ICON(kGliderPolys, 5.0f, 0.9f),      // kGlider
};
#undef PR_ICON

constexpr float kIconBaseScale = 0.8f;

bool isPlaneKind(SymbolKind kind) { return kind >= SymbolKind::kAirliner; }

const IconDef& iconFor(SymbolKind kind) {
  return kIcons[static_cast<int>(kind) - static_cast<int>(SymbolKind::kAirliner)];
}

/** Pixels per icon unit for this shape on this screen. */
float iconUnit(const IconDef& def) { return kIconBaseScale * def.scale * radar::pxf(1.0f); }

// ICAO type codes that pick a shape (the rest fall back to the category).
constexpr const char* kFourEngineTypes[] = {
    "B741", "B742", "B743", "B744", "B748", "A388", "A342", "A343", "A345",
    "A346", "A124", "A225", "IL96", "C17",  "C5M",  "B703", "B720", "DC85",
    "DC86", "DC87", "B461", "B462", "B463", "K35R", "B52",  "E3TF", "A400"};
constexpr const char* kTurbopropTypes[] = {
    "AT43", "AT44", "AT45", "AT46", "AT72", "AT73", "AT75", "AT76", "DH8A",
    "DH8B", "DH8C", "DH8D", "SF34", "SB20", "JS31", "JS32", "JS41", "B190",
    "BE20", "BE9L", "BE99", "C208", "PC12", "E120", "F50",  "F27",  "L410",
    "D328", "AN26", "AN24", "AN32", "SH36", "SH33", "DHC6", "DHC7", "C130",
    "C30J", "P180", "TBM7", "TBM8", "TBM9", "AC90", "B350", "SW4",  "DH2T"};
constexpr const char* kFastTypes[] = {
    "F16",  "F15",  "F18",  "F18H", "F18S", "F35",  "F22",  "EUFI", "TORN",
    "JAGR", "RFAL", "MIR2", "F4",   "F5",   "A10",  "HAWK", "T38",  "M346"};
constexpr const char* kSmallJetTypes[] = {
    "C25A", "C25B", "C25C", "C25M", "C510", "C525", "C550", "C560", "C56X",
    "C680", "C68A", "C700", "C750", "E50P", "E55P", "E545", "E550", "GLF2",
    "GLF3", "GLF4", "GLF5", "GLF6", "FA10", "FA20", "FA50", "FA7X", "FA8X",
    "F2TH", "F900", "CL30", "CL35", "CL60", "LJ35", "LJ45", "LJ60", "LJ75",
    "H25B", "H25C", "ASTR", "G150", "G280", "PRM1", "SF50", "EA50", "HDJT",
    "BE40", "C650", "GALX", "GLEX"};

template <size_t N>
bool typeIn(const char* type, const char* const (&list)[N]) {
  if (type[0] == '\0') return false;
  for (size_t i = 0; i < N; ++i) {
    if (strncmp(type, list[i], 4) == 0) return true;
  }
  return false;
}

SymbolKind symbolFor(const services::adsb::Aircraft& plane) {
  const char* c = plane.category;
  if (radar::settings().plane_style == 1) {
    if (!radar::settings().symbols) return SymbolKind::kAirliner;
    if (c[0] == 'A' && c[1] == '7') return SymbolKind::kRotor;
    if (c[0] == 'B') {
      if (c[1] == '1') return SymbolKind::kGlider;
      if (c[1] == '4') return SymbolKind::kLightProp;  // ultralight
      return SymbolKind::kLight;  // balloon, parachutist, drone: small arrow
    }
    if (typeIn(plane.type, kFourEngineTypes)) return SymbolKind::kFourEngine;
    if (typeIn(plane.type, kTurbopropTypes)) return SymbolKind::kTurboprop;
    if (typeIn(plane.type, kFastTypes)) return SymbolKind::kFast;
    if (typeIn(plane.type, kSmallJetTypes)) return SymbolKind::kSmallJet;
    if (c[0] == 'A') {
      if (c[1] == '1') return SymbolKind::kLightProp;
      if (c[1] == '2') return SymbolKind::kSmallJet;
      if (c[1] == '5') return SymbolKind::kWidebody;
      if (c[1] == '6') return SymbolKind::kFast;
    }
    return SymbolKind::kAirliner;
  }
  if (!radar::settings().symbols) return SymbolKind::kNormal;
  if (c[0] == 'A' && c[1] == '7') return SymbolKind::kRotor;
  if (c[0] == 'A' && c[1] == '5') return SymbolKind::kHeavy;
  if ((c[0] == 'A' && c[1] == '1') ||
      (c[0] == 'B' && (c[1] == '1' || c[1] == '4' || c[1] == '6'))) {
    return SymbolKind::kLight;  // light, glider, ultralight, drone
  }
  return SymbolKind::kNormal;
}

/** Size factor for the speed line's start (the nose tip): the arrow scale,
 *  or for plane shapes the factor that puts it at the icon's nose. */
float symbolScale(SymbolKind kind) {
  if (isPlaneKind(kind)) {
    const IconDef& def = iconFor(kind);
    return def.nose * iconUnit(def) / static_cast<float>(radar::kAircraftNoseLenPx);
  }
  switch (kind) {
    case SymbolKind::kLight: return radar::kLightAircraftScale;
    case SymbolKind::kHeavy: return radar::kHeavyAircraftScale;
    default: return 1.0f;
  }
}

void drawPlaneIcon(int cx, int cy, float heading_deg, uint16_t color,
                   SymbolKind kind, float enlarge = 1.0f) {
  constexpr float kDegToRad = 0.01745329252f;
  const IconDef& def = iconFor(kind);
  const float u = iconUnit(def) * enlarge;
  const float rad = heading_deg * kDegToRad;
  const float c = cosf(rad);
  const float sn = sinf(rad);
  auto place = [&](float x, float y, int* ox, int* oy) {
    *ox = cx + static_cast<int>(lroundf((x * c - y * sn) * u));
    *oy = cy + static_cast<int>(lroundf((x * sn + y * c) * u));
  };
  for (uint8_t k = 0; k < def.count; ++k) {
    const IconPoly& poly = def.polys[k];
    for (int side = 0; side < (poly.mirror ? 2 : 1); ++side) {
      const float sx = side == 0 ? 1.0f : -1.0f;
      int x0, y0, x1, y1, x2, y2;
      place(poly.p[0][0] * sx, poly.p[0][1], &x0, &y0);
      for (uint8_t i = 1; i + 1 < poly.n; ++i) {
        place(poly.p[i][0] * sx, poly.p[i][1], &x1, &y1);
        place(poly.p[i + 1][0] * sx, poly.p[i + 1][1], &x2, &y2);
        s_draw->fillTriangle(x0, y0, x1, y1, x2, y2, color);
      }
    }
  }
}

void drawAircraftSymbol(int cx, int cy, float heading_deg, uint16_t color,
                        SymbolKind kind) {
  if (kind == SymbolKind::kRotor) {
    drawRotorcraft(cx, cy, heading_deg, color);
  } else if (isPlaneKind(kind)) {
    drawPlaneIcon(cx, cy, heading_deg, color, kind);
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

// Labels placed so far this frame, for overlap avoidance.
struct TagRect {
  int x0, y0, x1, y1;
};
constexpr size_t kMaxPlacedTags = 24;
TagRect s_placed[kMaxPlacedTags];
size_t s_placed_count = 0;

void resetPlacedTags() { s_placed_count = 0; }

int placedOverlap(const TagRect& r) {
  int total = 0;
  for (size_t i = 0; i < s_placed_count; ++i) {
    const TagRect& p = s_placed[i];
    const int w = std::min(r.x1, p.x1) - std::max(r.x0, p.x0);
    const int h = std::min(r.y1, p.y1) - std::max(r.y0, p.y0);
    if (w > 0 && h > 0) total += w * h;
  }
  return total;
}

void rememberPlaced(const TagRect& r) {
  if (s_placed_count < kMaxPlacedTags) s_placed[s_placed_count++] = r;
}

struct TagLine {
  char text[14];
  uint16_t color;
  int8_t arrow;  // +1 climbing, -1 descending, 0 none
};

bool routeMismatchEnds(const services::adsb::Aircraft& p,
                       unsigned long base_ms, float from_lat, float from_lon,
                       float to_lat, float to_lon);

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
  const bool watched = isWatched(plane);
  const bool mil = showAsMilitary(plane);
  // The callsign stays white; the WATCH / MIL line below carries the colour.
  add(plane.callsign, emergency ? radar::kColorEmergency : radar::kColorLabel);
  // Why it's highlighted, so one alert colour is still readable.
  if (!emergency && watched) {
    add("WATCH", radar::kColorWatch);
  } else if (!emergency && mil) {
    add("MIL", radar::kColorMilitary);
  }
  // Short labels: callsign and route only, except for the highlighted plane.
  const bool full = focused || !radar::settings().short_labels;
  if (!full) {
    if (emergency && plane.squawk[0] != '\0') {
      char sq[12];
      snprintf(sq, sizeof(sq), "SQ %s", plane.squawk);
      add(sq, radar::kColorEmergency);
    }
  }
  if (radar::showRoutes() && plane.has_flight) {
    char route[12] = "";
    services::routes::cachedRoute(plane.callsign, route, sizeof(route));
    // A route that can't be this plane's (callsign reused) is better left off.
    float e[4];
    if (route[0] != '\0' && services::routes::cachedRouteEnds(plane.callsign, e) &&
        routeMismatchEnds(plane, 0, e[0], e[1], e[2], e[3])) {
      route[0] = '\0';
    }
    add(route, config::kUiDim);
  }
  if (full) add(plane.type, radar::kColorTagType);
  char alt[12];
  radar::formatAltitude(plane.on_ground, plane.alt_known, plane.alt_ft, alt,
                        sizeof(alt));
  if (full) add(alt, radar::kColorTagAltitude);
  if (full && alt[0] != '\0' && radar::settings().climb_arrows &&
      plane.rate_known && std::abs(plane.baro_rate) >= 300) {
    lines[count - 1].arrow = plane.baro_rate > 0 ? 1 : -1;
  }
  if (focused && plane.gs_knots > 0.0f) {
    char speed[12];
    radar::formatSpeed(plane.gs_knots, speed, sizeof(speed));
    add(speed, radar::kColorFocus);
  }
  if (full && emergency && plane.squawk[0] != '\0') {
    char sq[12];
    snprintf(sq, sizeof(sq), "SQ %s", plane.squawk);
    add(sq, radar::kColorEmergency);
  }
  if (count == 0) return;

  const int line_h = s_draw->fontHeight();
  constexpr int kArrowW = radar::px(9);  // arrow + gap
  int line_w[6] = {};
  for (int i = 0; i < count; ++i) {
    line_w[i] = static_cast<int>(s_draw->textWidth(lines[i].text)) +
                (lines[i].arrow != 0 ? kArrowW : 0);
  }
  auto widthOf = [&](int n) {
    int w = 0;
    for (int i = 0; i < n; ++i) w = std::max(w, line_w[i]);
    return w;
  };

  const int symbol_half =
      radar::kAircraftNoseLenPx + radar::kAircraftTailHalfPx;
  // Preferred side: west (left) planes get the tag on the right, toward the
  // centre; east planes on the left. Then try above/below and the other side,
  // and take the first spot that doesn't cover a label already placed
  // (nearest planes are labelled first, so they get the best spots).
  const bool preferred_right = x < radar::kCenterX;
  constexpr int g = radar::px(2);

  struct Spot {
    bool right = true;
    int anchor_x = 0;
    int ly = 0;
    int overlap = INT_MAX;
    TagRect rect = {};
  };
  auto findSpot = [&](int n) {
    const int bw = widthOf(n);
    const int bh = line_h * n;
    const int offsets[] = {0, -(bh / 2 + g), bh / 2 + g, -(bh + g), bh + g};
    Spot best;
    for (int side = 0; side < 2 && best.overlap > 0; ++side) {
      const bool right = side == 0 ? preferred_right : !preferred_right;
      int ax = 0;
      int left = 0;
      if (right) {
        ax = x + symbol_half + radar::kAircraftLabelGapPx;
        ax = std::min(ax, radar::kSize - bw - 1);
        left = ax;
      } else {
        ax = x - symbol_half - radar::kAircraftLabelGapPx;
        ax = std::max(ax, bw + 1);
        left = ax - bw;
      }
      for (int off : offsets) {
        int cy = y - bh / 2 + off;
        cy = std::max(1, std::min(cy, radar::kSize - bh - 1));
        const TagRect r = {left - 1, cy - 1, left + bw + 1, cy + bh + 1};
        const int overlap = placedOverlap(r);
        if (overlap < best.overlap) {
          best.overlap = overlap;
          best.ly = cy;
          best.right = right;
          best.anchor_x = ax;
          best.rect = r;
          if (overlap == 0) break;
        }
      }
    }
    return best;
  };

  Spot spot = findSpot(count);
  // Crowded: a plane that isn't the highlighted or an alert one gets a shorter
  // tag (callsign only) if that fits better, and none if even that would
  // mostly sit on top of another tag.
  if (spot.overlap > 0 && !focused && !emergency && !watched && !mil) {
    if (count > 1) {
      const Spot short_spot = findSpot(1);
      if (short_spot.overlap < spot.overlap) {
        spot = short_spot;
        count = 1;
      }
    }
    const int area = (spot.rect.x1 - spot.rect.x0) * (spot.rect.y1 - spot.rect.y0);
    if (spot.overlap * 2 > area) return;
  }
  const bool tag_on_right = spot.right;
  const int anchor_x = spot.anchor_x;
  int ly = spot.ly;
  rememberPlaced(spot.rect);
  s_draw->setTextDatum(tag_on_right ? textdatum_t::top_left
                                    : textdatum_t::top_right);

  for (int i = 0; i < count; ++i) {
    s_draw->setTextColor(lines[i].color, radar::kColorBackground);
    s_draw->drawString(lines[i].text, anchor_x, ly);
    if (lines[i].arrow != 0) {
      // Small up/down triangle on the outer side of the text.
      const int tw = s_draw->textWidth(lines[i].text);
      const int ax =
          tag_on_right ? anchor_x + tw + radar::px(2) : anchor_x - tw - kArrowW;
      const int my = ly + line_h / 2;
      const int a3 = radar::px(3), a4 = radar::px(4), a6 = radar::px(6);
      if (lines[i].arrow > 0) {
        s_draw->fillTriangle(ax + a3, my - a4, ax, my + a3, ax + a6, my + a3,
                             radar::kColorRoute);
      } else {
        s_draw->fillTriangle(ax + a3, my + a4, ax, my - a3, ax + a6, my - a3,
                             s_alt_colors[0]);
      }
    }
    ly += line_h;
  }
}

// Compact (12 bytes each): screen coordinates fit in 16 bits.
struct AircraftDrawItem {
  int32_t dist_sq = 0;
  int16_t x = 0;
  int16_t y = 0;
  uint8_t index = 0;
};

struct BeyondDotDrawItem {
  int32_t dist_sq = 0;
  int16_t x = 0;
  int16_t y = 0;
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
float s_edge_flash_bearing = -1.0f;  // compass degrees to the plane; <0 = whole ring

void startEdgeFlash(uint16_t color, unsigned long ms, float bearing_deg = -1.0f) {
  s_edge_flash_until_ms = millis() + ms;
  s_edge_flash_color = color;
  s_edge_flash_bearing = bearing_deg;
}

/** Direction on the screen (0 = up, clockwise) toward a plane, using the same
 *  turn as the plane's own position (facing setting and rotation trim). */
float bearingToPlane(const services::adsb::Aircraft& p) {
  const float east = static_cast<float>(p.lon - services::location::lon()) *
                     kKmPerDeg * services::location::cosLat();
  const float north =
      static_cast<float>(p.lat - services::location::lat()) * kKmPerDeg;
  if (fabsf(east) < 0.001f && fabsf(north) < 0.001f) return -1.0f;
  float right = 0.0f, up = 0.0f;
  radar::rotateForFacing(east, north, &right, &up);  // includes the rotation trim
  float b = atan2f(right, up) * 57.2957795f;
  if (b < 0.0f) b += 360.0f;
  return b;
}

void checkAlerts(const services::adsb::Aircraft* planes, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    const services::adsb::Aircraft& p = planes[i];
    if (p.military && s_mil_seen.note(p.hex)) {
      Serial.printf("Military aircraft: %s (%s)\n", p.callsign, p.type);
      if (radar::flashOnMilitary()) {
        startEdgeFlash(radar::kColorMilitary, 4000UL, bearingToPlane(p));
      }
    }
    if (isWatched(p) && s_watch_seen.note(p.hex)) {
      Serial.printf("Watchlist: %s (%s %s)\n", p.callsign, p.type, p.reg);
      startEdgeFlash(radar::kColorWatch, 6000UL, bearingToPlane(p));
    }
    if (p.emergency && s_emergency_seen.note(p.hex)) {
      Serial.printf("EMERGENCY: %s squawk %s\n", p.callsign, p.squawk);
      if (radar::settings().emergency) {
        startEdgeFlash(radar::kColorEmergency, 15000UL, bearingToPlane(p));
      }
    }
  }
}

/** Decide ONCE per frame whether the blinking ring is on. The L panel draws a
 *  frame in three strips, which takes long enough for the 250 ms blink phase to
 *  change part-way through: reading the clock per strip gave a ring that was
 *  on in some strips and off in others (a glitchy, sectioned flash). */
bool s_edge_flash_on = false;
uint8_t s_edge_level = 255;  // 0-255 brightness of the arc this frame

void sampleEdgeFlash() {
  s_edge_flash_on = false;
  if (s_edge_flash_until_ms == 0) return;
  const unsigned long now = millis();
  if (static_cast<long>(now - s_edge_flash_until_ms) >= 0) {
    s_edge_flash_until_ms = 0;
    return;
  }
  if (radar::settings().alert_pulse) {
    // Gentle pulse: fades between dim and full over about 2.4 s.
    const float t = static_cast<float>(now % 2400UL) / 2400.0f;
    const float f = 0.5f - 0.5f * cosf(t * 6.2831853f);  // 0..1
    s_edge_level = static_cast<uint8_t>(30.0f + 225.0f * f);
    s_edge_flash_on = true;
  } else {
    s_edge_level = 255;
    s_edge_flash_on = (now / 250UL) % 2UL == 0;  // ~2 Hz blink
  }
}

/** The arc colour at this frame's pulse brightness (black is the background). */
uint16_t edgeColor() {
  const uint16_t c = s_edge_flash_color;
  const uint32_t k = s_edge_level;
  const uint16_t r = static_cast<uint16_t>(((c >> 11) & 0x1F) * k / 255U);
  const uint16_t g = static_cast<uint16_t>(((c >> 5) & 0x3F) * k / 255U);
  const uint16_t b = static_cast<uint16_t>((c & 0x1F) * k / 255U);
  return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

/** Blinking ring around the screen edge while an alert is active. */
void drawEdgeFlash() {
  if (!s_edge_flash_on) return;
  const int r_out = radar::kCenterX - 1;
  const int r_in = r_out - radar::px(3);
  if (s_edge_flash_bearing < 0.0f) {  // direction unknown: whole ring
    s_draw->fillArc(radar::kCenterX, radar::kCenterY, r_in, r_out, 0.0f, 360.0f,
                    edgeColor());
    return;
  }
  // Only the stretch of edge toward the plane (60 degrees wide).
  float a0 = s_edge_flash_bearing - 90.0f - 30.0f;  // fillArc: 0 = 3 o'clock
  if (a0 < 0.0f) a0 += 360.0f;
  s_draw->fillArc(radar::kCenterX, radar::kCenterY, r_in, r_out, a0, a0 + 60.0f,
                  edgeColor());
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

// --- Focus: brackets on the nearest aircraft ---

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
  const int phase = static_cast<int>((s_frame_ms / 50UL) % 24UL);
  const int r = radar::px(5 + phase);
  s_draw->drawCircle(radar::kCenterX, radar::kCenterY, r, radar::kColorWatch);
  s_draw->drawCircle(radar::kCenterX, radar::kCenterY, r + 1, radar::kColorWatch);
}

// --- Big crisp text ---
// Drawn with a bitmap font in a small 1-bit sprite, then stamped onto the
// frame. Switching the frame itself to a bitmap font would free the smooth
// font and reload it every frame, which fragments the heap that HTTPS needs.
LGFX_Sprite s_text_sprite;
bool s_text_sprite_ready = false;
constexpr int kTextSpriteW = radar::px(220);
constexpr int kTextSpriteH = radar::px(46);

/** On the L, swap a scaled-up 12 pt font for the native 18 pt one (same
 *  size, sharp edges). 24 pt has no larger version, so it's still scaled. */
void setCrispFont(const lgfx::GFXfont* font) {
  if (config::kBoardL && font == &fonts::FreeSansBold12pt7b) {
    s_text_sprite.setFont(&fonts::FreeSansBold18pt7b);
    s_text_sprite.setTextSize(1);
    return;
  }
  s_text_sprite.setFont(font);
  s_text_sprite.setTextSize(config::kUiScale);  // bitmap font: x1.5 on the L
}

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
  setCrispFont(font);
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
  if (!s_text_sprite_ready) return radar::px(120);
  setCrispFont(font);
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
  using radar::px;  // no box behind the clock: the rings and lines show through
  // Smooth (anti-aliased) digits at their own size; the bitmap font stays as
  // the fallback if the clock font can't be loaded.
  if (displayFontLoadClock(*s_draw)) {
    constexpr int kDigitH = config::kBoardL ? 50 : 33;  // height of a digit
    s_draw->setTextSize(1.0f);
    s_draw->setTextDatum(textdatum_t::baseline_center);
    s_draw->setTextColor(radar::kColorClock);
    s_draw->drawString(hm, cx, cy - px(10) + kDigitH / 2);
    displayFontRestoreUi(*s_draw);
  } else {
    drawCrispText(hm, &fonts::FreeSansBold24pt7b, radar::kColorClock, cx,
                  cy - px(6));
  }

  initTagLabelMetrics();
  applyTagStyle();
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(config::kUiDim);  // no background fill
  const int date_y = cy + px(10) + px(6);  // air between the clock and the date
  s_draw->drawString(date, cx, date_y);

  int y = date_y + s_draw->fontHeight() + px(3);
  const radar::Settings& opts = radar::settings();
  if (opts.idle_stats) {
    const services::stats::DayStats d = services::stats::today();
#if defined(BOARD_L)
    // The 240 px screen is too tight for the count as well as the records.
    char line[24];
    snprintf(line, sizeof(line), "%u planes today", static_cast<unsigned>(d.planes));
    s_draw->setTextColor(config::kUiDim);
    s_draw->drawString(line, cx, y);
    y += s_draw->fontHeight() + px(5);
#endif

    // Today's records, one at a time: a small label, then who and how much.
    struct Record {
      const char* label;
      const char* callsign;
      char value[16];
    };
    Record recs[4];
    size_t n = 0;
    auto addRecord = [&](const char* label, const char* callsign) -> char* {
      recs[n].label = label;
      recs[n].callsign = callsign;
      recs[n].value[0] = '\0';
      return recs[n++].value;
    };
    if (d.highest_ft > 0 && d.highest_cs[0] != '\0') {
      radar::formatAltitude(false, true, d.highest_ft,
                            addRecord("Highest today", d.highest_cs), sizeof(recs[0].value));
    }
    if (d.fastest_kt > 0 && d.fastest_cs[0] != '\0') {
      radar::formatSpeed(static_cast<float>(d.fastest_kt),
                         addRecord("Fastest today", d.fastest_cs), sizeof(recs[0].value));
    }
    if (d.closest_km >= 0.0f && d.closest_cs[0] != '\0') {
      radar::formatDistance(d.closest_km, addRecord("Closest today", d.closest_cs),
                            sizeof(recs[0].value));
    }
    if (d.lowest_ft > 0 && d.lowest_cs[0] != '\0') {
      radar::formatAltitude(false, true, d.lowest_ft,
                            addRecord("Lowest today", d.lowest_cs), sizeof(recs[0].value));
    }
    if (n > 0) {
      const Record& r = recs[(s_frame_ms / 5000UL) % n];
      char rec_line[28];
      snprintf(rec_line, sizeof(rec_line), "%s %s", r.callsign, r.value);
      const int lh = s_draw->fontHeight();
      s_draw->setTextColor(config::kUiDim);
      s_draw->drawString(r.label, cx, y);
      s_draw->setTextColor(config::kUiRing);
      s_draw->drawString(rec_line, cx, y + lh + px(2));
    }
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

// --- Location not set: shown in the middle instead of planes and the clock ---
void drawLocationNotSet() {
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int lh = s_draw->fontHeight();
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(config::kUiWarn);
  s_draw->drawString("Location not set", cx, cy - lh - px(2));
  s_draw->setTextColor(config::kUiDim);
  s_draw->drawString("Set it on the settings page", cx, cy + px(2));
  s_draw->setTextDatum(textdatum_t::top_left);
}

// --- Radar sweep (cosmetic) ---
void drawSweep() {
  constexpr float kDegToRad = 0.01745329252f;
  constexpr unsigned long kPeriodMs = 4000;
  const float a0 = 360.0f * static_cast<float>(s_frame_ms % kPeriodMs) / kPeriodMs;
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int r = radar::kGridOuterRadius - 1;
  // Fading tail behind the leading edge: a filled wedge of thin slices, each
  // a little dimmer than the one in front. Slices overlap slightly so no gaps
  // show at the rim, however far the sweep has moved since the last redraw.
  constexpr int kSlices = 14;
  constexpr float kSliceDeg = 3.0f;
  const uint16_t bg = radar::kColorBackground;
  const uint16_t fg = radar::kColorSweep;
  auto mix = [&](int num) -> uint16_t {  // num/16 of the way from fg to bg
    const int r = ((fg >> 11) * (16 - num) + (bg >> 11) * num) / 16;
    const int g = (((fg >> 5) & 0x3F) * (16 - num) + ((bg >> 5) & 0x3F) * num) / 16;
    const int b = ((fg & 0x1F) * (16 - num) + (bg & 0x1F) * num) / 16;
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
  };
  const float rr = static_cast<float>(r);
  for (int k = kSlices; k >= 1; --k) {
    const float a_hi = (a0 - (k - 1) * kSliceDeg) * kDegToRad;
    const float a_lo = (a0 - k * kSliceDeg - 0.6f) * kDegToRad;
    // Fade to ~15% of the sweep colour at the far end of the tail.
    const uint16_t c = mix(1 + (13 * k) / kSlices);
    s_draw->fillTriangle(cx, cy,
                         cx + static_cast<int>(lroundf(sinf(a_hi) * rr)),
                         cy - static_cast<int>(lroundf(cosf(a_hi) * rr)),
                         cx + static_cast<int>(lroundf(sinf(a_lo) * rr)),
                         cy - static_cast<int>(lroundf(cosf(a_lo) * rr)), c);
  }
  const float a = a0 * kDegToRad;
  s_draw->drawLine(cx, cy, cx + static_cast<int>(lroundf(sinf(a) * rr)),
                   cy - static_cast<int>(lroundf(cosf(a) * rr)), fg);
}

// --- Message banner (web endpoint) ---
void drawMessage() {
  char msg[64];
  if (!services::remote::currentMessage(msg, sizeof(msg))) return;
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  constexpr int kMaxW = px(190);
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
  w = std::min(w, px(214));
  const int h = line_h * lines + px(10);
  const int top = radar::kCenterY + px(34);
  s_draw->fillRoundRect(radar::kCenterX - w / 2 - px(8), top, w + px(16), h,
                        px(8), radar::kColorBackground);
  s_draw->drawRoundRect(radar::kCenterX - w / 2 - px(8), top, w + px(16), h,
                        px(8), radar::kColorFocus);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(line1, radar::kCenterX, top + px(5));
  if (lines == 2) {
    s_draw->drawString(line2, radar::kCenterX, top + px(5) + line_h);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

// --- Plane info mode ---
// A long press highlights one plane (nearest first; taps step outward) and a
// card on the other half of the screen shows its details.
bool s_info_active = false;
bool s_info_card_top = false;  // plane info card is on the top half
bool s_globe_shown = false;    // this frame is the route globe (no compass letters)
bool s_idle_fade = false;      // idle clock showing: grid drawn dimmer so the time reads
bool s_info_step = false;       // a tap asked for the next plane
char s_info_hex[7] = "";        // the highlighted plane, by ICAO address
int s_info_index = -1;          // its index in this frame's snapshot, or -1
int s_info_pos = 0;             // its place among the planes on screen (1 = nearest), 0 = none
int s_info_total = 0;           // how many planes are on screen
// Auto label cycling: one plane at a time carries its label, the rest none.
char s_spot_hex[7] = "";           // the plane currently labelled, by ICAO address
unsigned long s_spot_next_ms = 0;  // when to move on to the next plane
int s_hold_hint = 0;  // button held: 0 none, -1 "let go: change range", -2 "let go: show IP", N = reset in N s

bool looksLikeAirlineCallsign(const services::adsb::Aircraft& p) {
  const char* cs = p.callsign;
  return p.has_flight && strlen(cs) >= 4 &&
         isalpha(static_cast<unsigned char>(cs[0])) &&
         isalpha(static_cast<unsigned char>(cs[1])) &&
         isalpha(static_cast<unsigned char>(cs[2])) &&
         isdigit(static_cast<unsigned char>(cs[3]));
}

/** Routes are looked up by callsign, and airlines reuse callsigns, so the
 *  route found can belong to a different flight. True when the plane can't be
 *  on it: its distances to the two airports add up to far more than the route
 *  itself (it is outside a wide ellipse around the route). Unknown positions
 *  count as a match. */
bool routeMismatchEnds(const services::adsb::Aircraft& p,
                       unsigned long base_ms, float from_lat, float from_lon,
                       float to_lat, float to_lon) {
  float lat = 0.0f;
  float lon = 0.0f;
  extrapolatedLatLon(p, base_ms, &lat, &lon);
  auto km = [](float la1, float lo1, float la2, float lo2) {
    constexpr float kRad = 0.01745329252f;
    const float p1 = la1 * kRad, p2 = la2 * kRad;
    const float dp = p2 - p1, dl = (lo2 - lo1) * kRad;
    const float a = sinf(dp / 2) * sinf(dp / 2) +
                    cosf(p1) * cosf(p2) * sinf(dl / 2) * sinf(dl / 2);
    return 12742.0f * asinf(std::min(1.0f, sqrtf(a)));
  };
  const float route = km(from_lat, from_lon, to_lat, to_lon);
  const float d_from = km(lat, lon, from_lat, from_lon);
  const float d_to = km(lat, lon, to_lat, to_lon);
  // 1) Position: far outside the ellipse around the route.
  if (d_from + d_to - route > 100.0f + 0.1f * route) return true;
  // 2) Heading: mid-flight and clearly flying away from the destination
  //    (catches the same route flown the other way, or a different leg that
  //    runs along the same line). Not near either end, where turns are normal.
  if (!p.on_ground && p.gs_knots > 100.0f && d_from > 60.0f && d_to > 60.0f) {
    constexpr float kRad = 0.01745329252f;
    const float dl = (to_lon - lon) * kRad;
    const float y = sinf(dl) * cosf(to_lat * kRad);
    const float x = cosf(lat * kRad) * sinf(to_lat * kRad) -
                    sinf(lat * kRad) * cosf(to_lat * kRad) * cosf(dl);
    const float bearing = atan2f(y, x) / kRad;  // plane -> destination
    const float diff = fabsf(fmodf(p.track_deg - bearing + 540.0f, 360.0f) - 180.0f);
    if (diff > 110.0f) return true;
  }
  return false;
}

bool routeMismatch(const services::adsb::Aircraft& p,
                   const services::routes::Details& d, unsigned long base_ms) {
  if (!d.has_coords) return false;
  return routeMismatchEnds(p, base_ms, d.from_lat, d.from_lon, d.to_lat,
                           d.to_lon);
}

/** `base` followed by 0-3 dots that cycle (padded with spaces to a fixed
 *  width, so centred text doesn't shift): shows a lookup is in progress. */
const char* withBusyDots(const char* base, char* buf, size_t len) {
  const int n = static_cast<int>((s_frame_ms / 350UL) % 4UL);
  snprintf(buf, len, "%s%.*s%.*s", base, n, "...", 3 - n, "   ");
  return buf;
}

/** Shorten `buf` with ".." until it fits `max_w` in the current font. */
void fitText(char* buf, int max_w) {
  size_t len = strlen(buf);
  if (s_draw->textWidth(buf) <= max_w) return;
  while (len > 2) {
    buf[--len] = '\0';
    buf[len - 1] = '.';
    buf[len - 2] = '.';
    if (s_draw->textWidth(buf) <= max_w) return;
  }
}

/** Horizontal arrow from x0 to x1 (pointing right), centred on y. */
void drawRightArrow(int x0, int x1, int y, uint16_t color) {
  using radar::px;
  const int head = px(4);
  s_draw->fillRect(x0, y - std::max(1, px(1)) / 2, x1 - x0 - head + 1,
                   std::max(1, px(1)), color);
  s_draw->fillTriangle(x1, y, x1 - head, y - head, x1 - head, y + head, color);
}

void drawSideLabels();
void drawScaleLabel(int cx, int cy, int outer_radius);
void drawCenterDot(int cx, int cy);

void drawInfoCard(const services::adsb::Aircraft* planes, unsigned long base_ms,
                  int sel_y) {
  using radar::px;
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int radius = radar::kSize / 2;
  // The card goes on the half of the screen away from the plane. Its edge
  // lies exactly on the radar's W-E line, turned with the rotation setting
  // so the two stay lined up.
  const bool top = s_info_index >= 0 && sel_y > cy;
  s_info_card_top = top;
  const int edge = cy;
  {
    int x0 = cx - radar::kSize, y0 = cy;
    int x1 = cx + radar::kSize, y1 = cy;
    int nx = cx, ny = top ? cy - radar::kSize : cy + radar::kSize;
    radar::rotateScreenPoint(cx, cy, &x0, &y0);
    radar::rotateScreenPoint(cx, cy, &x1, &y1);
    radar::rotateScreenPoint(cx, cy, &nx, &ny);
    const int dx = nx - cx;
    const int dy = ny - cy;
    s_draw->fillTriangle(x0, y0, x1, y1, x1 + dx, y1 + dy, radar::kColorBackground);
    s_draw->fillTriangle(x0, y0, x1 + dx, y1 + dy, x0 + dx, y0 + dy,
                         radar::kColorBackground);
    s_draw->drawWideLine(x0, y0, x1, y1, std::max(0.5f, radar::px(1) / 2.0f),
                         config::kUiRing);  // same weight as the rings
    drawSideLabels();
    drawScaleLabel(cx, cy, radar::kGridOuterRadius);
    drawCenterDot(cx, cy);
  }

  // Distance from the divider line, growing outward (clear of the W/E
  // labels and any tilt of the line).
  int used = px(9);
  auto nextRow = [&](int h) {
    const int y = top ? edge - used - h : edge + used;
    used += h;
    return y;
  };
  // Horizontal centre for a row at y..y+h: on the radar's N-S axis, which the
  // Rotate setting tilts (the text itself stays level), so the card lines up
  // with the line below it.
  auto midX = [&](int y, int h) {
    int x = cx;
    int ym = y + h / 2;
    radar::rotateScreenPoint(cx, cy, &x, &ym);
    return x;
  };
  // Usable width of a row at y..y+h on the round screen.
  auto rowWidth = [&](int y, int h) {
    const int far = std::max(std::abs(y - cy), std::abs(y + h - cy));
    if (far >= radius) return 0;
    return 2 * static_cast<int>(sqrtf(static_cast<float>(radius * radius - far * far))) -
           px(14);
  };

  initTagLabelMetrics();
  applyTagStyle();
  const int line_h = s_draw->fontHeight() + px(2);
  s_draw->setTextDatum(textdatum_t::top_center);

  // One centred line. Long text is shortened with ".." when `shorten` is
  // set; otherwise a line that doesn't fit is left out (returns false).
  auto textRow = [&](const char* text, uint16_t color, bool shorten = true) {
    if (text[0] == '\0') return true;
    const int y = top ? edge - used - line_h : edge + used;
    const int w = rowWidth(y, line_h);
    if (w < px(40)) return false;
    if (!shorten && s_draw->textWidth(text) > w) return false;
    nextRow(line_h);
    char buf[40];
    strncpy(buf, text, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    fitText(buf, w);
    s_draw->setTextColor(color, radar::kColorBackground);
    s_draw->drawString(buf, midX(y, line_h), y);
    return true;
  };

  // Two short items side by side on one line if they fit, else one per line
  // (each left out if it doesn't fit). Either may be empty.
  auto pairRow = [&](const char* a, uint16_t ca, const char* b, uint16_t cb) {
    if (a[0] == '\0' || b[0] == '\0') {
      textRow(a[0] != '\0' ? a : b, a[0] != '\0' ? ca : cb, false);
      return;
    }
    const int gap = px(12);
    const int aw = s_draw->textWidth(a);
    const int bw = s_draw->textWidth(b);
    const int y = top ? edge - used - line_h : edge + used;
    if (aw + gap + bw <= rowWidth(y, line_h)) {
      nextRow(line_h);
      const int x = midX(y, line_h) - (aw + gap + bw) / 2;
      s_draw->setTextDatum(textdatum_t::top_left);
      s_draw->setTextColor(ca, radar::kColorBackground);
      s_draw->drawString(a, x, y);
      s_draw->setTextColor(cb, radar::kColorBackground);
      s_draw->drawString(b, x + aw + gap, y);
      s_draw->setTextDatum(textdatum_t::top_center);
      return;
    }
    textRow(a, ca, false);
    textRow(b, cb, false);
  };

  // The airline name, with a small tail-fin chip of its livery colours in front
  // when we know them. Plain text when we don't, or when the row is too narrow.
  auto airlineRow = [&](const char* name, const char* code) {
    uint8_t n = 0;
    const uint8_t(*rgb)[3] = data::airlineColors(code, &n);
    // The row is taller than a text row, so the chip has clear space above
    // and below it, away from the lines either side.
    const int pad = px(2);
    const int h = line_h + 2 * pad;
    const int y = top ? edge - used - h : edge + used;
    const int band = px(5);
    const int lean = px(8);  // a strong slant, so it can't be mistaken for a flag
    const int chip_w = n * band + lean;
    const int gap = px(6);
    const int avail = rowWidth(y, h);
    if (rgb == nullptr || avail < px(40) + chip_w + gap) {
      textRow(name, config::kUiDim);
      return;
    }
    nextRow(h);
    char buf[40];
    strncpy(buf, name, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    fitText(buf, avail - chip_w - gap);
    const int tw = s_draw->textWidth(buf);
    const int x0 = midX(y, h) - (chip_w + gap + tw) / 2;
    // Centre the chip on the letters (cap height), not on the whole text
    // line: the line box has more empty space below the baseline, so a chip
    // centred on it sits too low.
    const int mid = y + pad + (line_h * 46) / 100;
    const int half = (line_h * 31) / 100;
    const int y0 = mid - half;
    const int y1 = mid + half;
    auto quad = [&](int ax, int ay, int bx, int by, int cx2, int cy2, int dx, int dy,
                    uint16_t col) {
      s_draw->fillTriangle(ax, ay, bx, by, cx2, cy2, col);
      s_draw->fillTriangle(ax, ay, cx2, cy2, dx, dy, col);
    };
    // Thin frame first, so dark or white bands still show against the background.
    quad(x0 - 1, y1 + 1, x0 + lean, y0 - 1, x0 + n * band + lean + 1, y0 - 1,
         x0 + n * band, y1 + 1, panelColor(70, 80, 90));
    for (uint8_t k = 0; k < n; ++k) {
      const int bx = x0 + k * band;
      quad(bx, y1, bx + lean, y0, bx + lean + band, y0, bx + band, y1,
           panelColor(rgb[k][0], rgb[k][1], rgb[k][2]));
    }
    s_draw->setTextDatum(textdatum_t::top_left);
    s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
    s_draw->drawString(buf, x0 + chip_w + gap, y + pad);
    s_draw->setTextDatum(textdatum_t::top_center);
  };

  if (s_info_index < 0) {
    used += px(10);
    textRow("No planes on screen", radar::kColorLabel);
    s_draw->setTextDatum(textdatum_t::top_left);
    return;
  }
  const services::adsb::Aircraft& p = planes[s_info_index];

  // Route details: looked up once per frame (later strips reuse them).
  static services::routes::Details det;
  static services::routes::DetailState det_state = services::routes::DetailState::kNone;
  if (s_first_pass) {
    det_state = looksLikeAirlineCallsign(p)
                    ? services::routes::details(p.callsign, &det)
                    : services::routes::DetailState::kNone;
  }
  const bool found = det_state == services::routes::DetailState::kFound;

  // Header: aircraft icon (pointing the way it flies), the flag of the
  // country it's registered in, callsign.
  const uint8_t* flag = flags::flagForHex(p.hex);
  const lgfx::GFXfont* big = &fonts::FreeSansBold12pt7b;
  const int head_h = px(30);
  const int head_y = nextRow(head_h);
  const int mid = head_y + head_h / 2;
  const int icon_w = px(24);
  const int call_w = crispTextWidth(p.callsign, big);
  const int badge_w = flag != nullptr ? flags::kFlagW : 0;
  const int total = icon_w + px(6) + (badge_w > 0 ? badge_w + px(6) : 0) + call_w;
  int x = midX(head_y, head_h) - total / 2;

  const uint16_t icon_color = aircraftColor(p);
  const float heading = radar::screenHeadingDeg(p.nose_deg);
  const char* cat = p.category;
  if (cat[0] == 'A' && cat[1] == '7') {
    // Helicopter: hub and crossed blades, drawn large.
    constexpr float kDegToRad = 0.01745329252f;
    const int ix = x + icon_w / 2;
    s_draw->fillCircle(ix, mid, px(4), icon_color);
    for (int k = 0; k < 2; ++k) {
      const float rad = (heading + 45.0f + 90.0f * k) * kDegToRad;
      const int dx = static_cast<int>(lroundf(sinf(rad) * px(11)));
      const int dy = static_cast<int>(lroundf(cosf(rad) * px(11)));
      s_draw->drawWideLine(ix - dx, mid + dy, ix + dx, mid - dy, radar::pxf(1.2f),
                           icon_color);
    }
  } else if (isPlaneKind(symbolFor(p))) {
    // Plane style: the same shape as on the radar, enlarged to fill the badge.
    drawPlaneIcon(x + icon_w / 2, mid, heading, icon_color, symbolFor(p), 1.15f);
  } else {
    const bool light = (cat[0] == 'A' && cat[1] == '1') ||
                       (cat[0] == 'B' && (cat[1] == '1' || cat[1] == '4' || cat[1] == '6'));
    const bool heavy = cat[0] == 'A' && cat[1] == '5';
    drawHeadingTriangle(x + icon_w / 2, mid, heading, icon_color,
                        light ? 1.4f : heavy ? 2.2f : 1.8f);
  }
  x += icon_w + px(6);

  if (flag != nullptr) {
    const int fy = mid - flags::kFlagH / 2;
    s_draw->pushImage(x, fy, flags::kFlagW, flags::kFlagH,
                      reinterpret_cast<const lgfx::rgb332_t*>(flag));
    // A thin frame so white or black flags don't melt into the background.
    s_draw->drawRect(x - 1, fy - 1, flags::kFlagW + 2, flags::kFlagH + 2,
                     panelColor(70, 80, 90));
    x += badge_w + px(6);
  }
  drawCrispText(p.callsign, big, radar::kColorLabel, x + call_w / 2, mid);

  // Airline (or why there isn't one yet).
  if (found && det.airline[0] != '\0') {
    airlineRow(det.airline, det.airline_code);
  } else if (det_state == services::routes::DetailState::kPending) {
    char busy[32];
    textRow(withBusyDots("Looking up route", busy, sizeof(busy)),
            radar::kColorTagType);
  } else if (showAsMilitary(p)) {
    textRow("Military", radar::kColorMilitary);
  }

  // Aircraft type in full ("Boeing 737-800") when we know the name; the bare
  // code stays further down for types that aren't in the table.
  const char* type_name = data::aircraftTypeName(p.type);
  if (type_name != nullptr) textRow(type_name, radar::kColorLabel);

  // Route: cities when they fit, else airport codes, with an arrow between.
  if (found && det.from_code[0] != '\0' && det.to_code[0] != '\0' &&
      strcmp(det.from_code, det.to_code) == 0) {
    // Same airport at both ends (circuits, or a callsign reused elsewhere):
    // only say so if the plane really is around there.
    if (!routeMismatch(p, det, base_ms)) {
      char rt[24];
      snprintf(rt, sizeof(rt), "Round trip: %s", det.from_code);
      textRow(rt, radar::kColorRoute);
    }
  } else if (found && det.from_code[0] != '\0' && det.to_code[0] != '\0' &&
             !routeMismatch(p, det, base_ms)) {
    const int y = nextRow(line_h);
    const int w = rowWidth(y, line_h);
    const int arrow_w = px(18);
    const char* from = det.from_city[0] != '\0' ? det.from_city : det.from_code;
    const char* to = det.to_city[0] != '\0' ? det.to_city : det.to_code;
    if (s_draw->textWidth(from) + s_draw->textWidth(to) + arrow_w > w) {
      from = det.from_code;
      to = det.to_code;
    }
    const int fw = s_draw->textWidth(from);
    const int tw = s_draw->textWidth(to);
    if (fw + tw + arrow_w <= w) {
      int rx = midX(y, line_h) - (fw + tw + arrow_w) / 2;
      s_draw->setTextDatum(textdatum_t::top_left);
      s_draw->setTextColor(radar::kColorRoute, radar::kColorBackground);
      s_draw->drawString(from, rx, y);
      rx += fw;
      drawRightArrow(rx + px(4), rx + arrow_w - px(4), y + line_h / 2 - px(1),
                     radar::kColorRoute);
      s_draw->drawString(to, rx + arrow_w, y);
      s_draw->setTextDatum(textdatum_t::top_center);
    }
  }

  // Altitude (with a climb/descent arrow) and speed.
  {
    char alt[12];
    radar::formatAltitude(p.on_ground, p.alt_known, p.alt_ft, alt, sizeof(alt));
    char line[32] = "";
    if (alt[0] != '\0' && p.gs_knots > 0.0f) {
      char spd[12];
      radar::formatSpeed(p.gs_knots, spd, sizeof(spd));
      snprintf(line, sizeof(line), "%s  %s", alt, spd);
    } else if (alt[0] != '\0') {
      snprintf(line, sizeof(line), "%s", alt);
    }
    if (line[0] != '\0') {
      const int y = nextRow(line_h);
      const int w = rowWidth(y, line_h);
      const bool arrow = p.rate_known && std::abs(p.baro_rate) >= 300;
      const int aw = arrow ? px(10) : 0;
      if (w >= s_draw->textWidth(line) + aw) {
        const int lw = s_draw->textWidth(line);
        const int lx = midX(y, line_h) - (lw + aw) / 2;
        if (arrow) {
          const int ay = y + line_h / 2 - px(1);
          const int a = px(4);
          if (p.baro_rate > 0) {
            s_draw->fillTriangle(lx + a, ay - a, lx, ay + a, lx + 2 * a, ay + a,
                                 radar::kColorTagAltitude);
          } else {
            s_draw->fillTriangle(lx + a, ay + a, lx, ay - a, lx + 2 * a, ay - a,
                                 radar::kColorTagAltitude);
          }
        }
        s_draw->setTextDatum(textdatum_t::top_left);
        s_draw->setTextColor(radar::kColorTagAltitude, radar::kColorBackground);
        s_draw->drawString(line, lx + aw, y);
        s_draw->setTextDatum(textdatum_t::top_center);
      }
    }
  }

  // Climb or descent rate, and which way it's heading. With the full type
  // name on the card there is a row less to spare: the rate is then left to
  // the arrow beside the altitude, and the heading joins the distance row.
  char hdg[16] = "";
  if (p.gs_knots > 30.0f) {
    snprintf(hdg, sizeof(hdg), "Hdg %03d\xC2\xB0",
             static_cast<int>(lroundf(p.track_deg)) % 360);
  }
  if (type_name == nullptr) {
    char rate[20] = "";
    if (p.rate_known && std::abs(p.baro_rate) >= 100 && !p.on_ground) {
      if (radar::settings().alt_unit == 1) {
        snprintf(rate, sizeof(rate), "%+.1f m/s", p.baro_rate * 0.00508f);
      } else {
        snprintf(rate, sizeof(rate), "%+d ft/min", static_cast<int>(p.baro_rate));
      }
    }
    pairRow(rate, radar::kColorTagAltitude, hdg, radar::kColorLabel);
  }

  // How far away and which way to look, with the aircraft type (or heading).
  {
    float lat = 0.0f;
    float lon = 0.0f;
    extrapolatedLatLon(p, base_ms, &lat, &lon);
    const float east = static_cast<float>(lon - services::location::lon()) *
                       kKmPerDeg * services::location::cosLat();
    const float north =
        static_cast<float>(lat - services::location::lat()) * kKmPerDeg;
    const float dist = sqrtf(east * east + north * north);
    float brg = atan2f(east, north) * 57.2957795f;
    if (brg < 0.0f) brg += 360.0f;
    static const char* const kPoints[] = {"N", "NE", "E", "SE",
                                          "S", "SW", "W", "NW"};
    const char* dir = kPoints[static_cast<int>((brg + 22.5f) / 45.0f) % 8];
    char d[12];
    radar::formatDistance(dist, d, sizeof(d));
    char line[24];
    snprintf(line, sizeof(line), "%s %s", d, dir);
    if (type_name != nullptr) {
      pairRow(line, radar::kColorLabel, hdg, radar::kColorLabel);
    } else {
      pairRow(line, radar::kColorLabel, p.type, radar::kColorTagType);
    }
  }

  // Registration and squawk code.
  {
    char sq[12] = "";
    if (p.squawk[0] != '\0') snprintf(sq, sizeof(sq), "Sq %s", p.squawk);
    pairRow(p.reg, radar::kColorTagType, sq, radar::kColorLabel);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

// Why the globe isn't showing although the button is held in plane info:
// 0 nothing to say, 1 route still being looked up, 2 no route known,
// 3 same airport at both ends, 4 route found is for another flight,
// 5 the two airports are too close together to draw.
int s_globe_note = 0;

void drawGlobeNote() {
  if (s_globe_note == 0) return;
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  const char* l1 = "No route";
  const char* l2 = "for this plane";
  char busy[24];
  if (s_globe_note == 1) {
    l1 = "Looking up";
    l2 = withBusyDots("route", busy, sizeof(busy));
  } else if (s_globe_note == 3) {
    l1 = "Round trip";
    l2 = "no route to show";
  } else if (s_globe_note == 5) {
    l1 = "Airports too close";
    l2 = "to draw a route";
  } else if (s_globe_note == 4) {
    l1 = "Route doesn't";
    l2 = "match this plane";
  }
  const int line_h = s_draw->fontHeight();
  const int w = std::max(s_draw->textWidth(l1), s_draw->textWidth(l2));
  const int h = line_h * 2 + px(12);
  const int left = radar::kCenterX - w / 2 - px(10);
  const int top = radar::kCenterY - h / 2;
  s_draw->fillRoundRect(left, top, w + px(20), h, px(8), radar::kColorBackground);
  s_draw->drawRoundRect(left, top, w + px(20), h, px(8), config::kUiLine);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(radar::kColorLabel, radar::kColorBackground);
  s_draw->drawString(l1, radar::kCenterX, top + px(6));
  s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
  s_draw->drawString(l2, radar::kCenterX, top + px(6) + line_h);
  s_draw->setTextDatum(textdatum_t::top_left);
}

// Shown while the button is held: what letting go will do, then a countdown
// to the reset.
void drawHoldHint() {
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  char l1[32];
  char l2[32];
  if (s_hold_hint == -2) {
    snprintf(l1, sizeof(l1), "Let go: show IP");
    snprintf(l2, sizeof(l2), "Hold %lu s: reset",
             static_cast<unsigned long>(config::kBootResetHoldMs / 1000UL));
  } else if (s_hold_hint < 0) {
    if (s_info_active) {
      snprintf(l1, sizeof(l1), "Let go: back to radar");
    } else {
      // Say which range this changes, and to what (with no planes on screen
      // there is nothing else to show it).
      char now_label[12];
      char next_label[12];
      radar::formatCurrentRing3Label(now_label, sizeof(now_label));
      radar::formatRing3Label(
          next_label, sizeof(next_label),
          radar::kRangePresets[(radar::rangeIndex() + 1) % radar::kRangePresetCount].ring3_km,
          radar::useMiles());
      snprintf(l1, sizeof(l1), "Range %s to %s", now_label, next_label);
    }
    snprintf(l2, sizeof(l2), "Let go to change");
  } else {
    snprintf(l1, sizeof(l1), "Reset in %d...", s_hold_hint);
    snprintf(l2, sizeof(l2), "Let go to cancel");
  }
  const int line_h = s_draw->fontHeight();
  const int w = std::max(s_draw->textWidth(l1), s_draw->textWidth(l2));
  const int h = line_h * 2 + px(12);
  const int left = radar::kCenterX - w / 2 - px(10);
  const int top = radar::kCenterY - h / 2;
  s_draw->fillRoundRect(left, top, w + px(20), h, px(8), radar::kColorBackground);
  s_draw->drawRoundRect(left, top, w + px(20), h, px(8),
                        s_hold_hint < 0 ? config::kUiLine : radar::kColorEmergency);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(s_hold_hint < 0 ? config::kUiRing : radar::kColorEmergency,
                       radar::kColorBackground);
  s_draw->drawString(l1, radar::kCenterX, top + px(6));
  s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
  s_draw->drawString(l2, radar::kCenterX, top + px(6) + line_h);
  s_draw->setTextDatum(textdatum_t::top_left);
}

// "Range 25km" in the middle for a moment after the range changes, so it is
// clear what it is now even with no planes on screen.
unsigned long s_range_toast_until_ms = 0;
char s_range_toast_l1[12] = "";
char s_range_toast[12] = "";  // second line; empty = a one-line box
bool s_range_toast_warn = false;  // amber text (a warning) instead of green
bool s_feed_stale = false;        // no fresh aircraft data for a while
unsigned long s_data_ms = 0;      // when the latest aircraft data arrived
unsigned long s_range_toast_since_ms = 0;
bool s_range_toast_wait_data = false;  // keep showing until data for the new range is in

void drawRangeToast() {
  if (s_range_toast_until_ms == 0) return;
  bool done = static_cast<long>(millis() - s_range_toast_until_ms) >= 0;
  if (s_range_toast_wait_data && millis() - s_range_toast_since_ms >= 1500UL &&
      s_data_ms != 0 && static_cast<long>(s_data_ms - s_range_toast_since_ms) > 0) {
    done = true;  // planes for the new range have arrived
  }
  if (done) {
    s_range_toast_until_ms = 0;
    s_range_toast_wait_data = false;
    return;
  }
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  const bool two = s_range_toast[0] != '\0';
  const int line_h = s_draw->fontHeight();
  const int w = std::max(s_draw->textWidth(s_range_toast_l1), s_draw->textWidth(s_range_toast));
  const int h = line_h * (two ? 2 : 1) + px(12);
  const int left = radar::kCenterX - w / 2 - px(10);
  const int top = radar::kCenterY - h / 2;
  s_draw->fillRoundRect(left, top, w + px(20), h, px(8), radar::kColorBackground);
  s_draw->drawRoundRect(left, top, w + px(20), h, px(8), config::kUiLine);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(s_range_toast_warn ? config::kUiWarn : (two ? config::kUiDim : config::kUiRing),
                       radar::kColorBackground);
  s_draw->drawString(s_range_toast_l1, radar::kCenterX, top + px(6));
  if (two) {
    s_draw->setTextColor(config::kUiRing, radar::kColorBackground);
    s_draw->drawString(s_range_toast, radar::kCenterX, top + px(6) + line_h);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

// Steady "No data" box while the feed is quiet (same look as the pop-ups).
void drawNoData() {
  if (!s_feed_stale) return;
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  const char* msg = "No data";
  const int line_h = s_draw->fontHeight();
  const int w = s_draw->textWidth(msg);
  const int h = line_h + px(12);
  const int left = radar::kCenterX - w / 2 - px(10);
  const int top = radar::kCenterY + px(52) - h / 2;
  s_draw->fillRoundRect(left, top, w + px(20), h, px(8), radar::kColorBackground);
  s_draw->drawRoundRect(left, top, w + px(20), h, px(8), config::kUiLine);
  s_draw->setTextDatum(textdatum_t::top_center);
  s_draw->setTextColor(config::kUiWarn, radar::kColorBackground);
  s_draw->drawString(msg, radar::kCenterX, top + px(6));
  s_draw->setTextDatum(textdatum_t::top_left);
}

/** Anti-aliased ring (a circle of short wide-line segments): drawCircle in a
 *  loop looked jagged, especially on the L. */
void drawSmoothRing(int x, int y, int r, float half_width, uint16_t color) {
  constexpr int kSegments = 28;
  constexpr float kStep = 6.2831853f / kSegments;
  float px0 = x + static_cast<float>(r);
  float py0 = static_cast<float>(y);
  for (int k = 1; k <= kSegments; ++k) {
    const float px1 = x + r * cosf(k * kStep);
    const float py1 = y + r * sinf(k * kStep);
    s_draw->drawWideLine(px0, py0, px1, py1, half_width, color);
    px0 = px1;
    py0 = py1;
  }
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

// --- Route globe ---
// Holding the button in plane info swaps the radar for a globe showing where the
// highlighted plane is on its route: dotted land, the great-circle route
// (solid where it has flown, dotted ahead), both airports and the plane. It
// only shows once the route's airport positions are known; until then (or
// for planes without a route) the normal radar and card stay up.
bool s_globe_wanted = false;
bool s_qr_wanted = false;   // plane info is showing the QR screen
bool s_qr_have = false;     // the plane for the QR screen has been picked
char s_qr_hex[7] = "";
char s_qr_call[9] = "";

namespace globe {

constexpr float kDeg2Rad = 0.01745329252f;
constexpr float kRad2Deg = 57.2957795f;
constexpr int kWinR = radar::kSize * 30 / 100;       // visible disc radius
constexpr int kCx = radar::kCenterX;
constexpr int kCy = radar::kSize * 48 / 100;      // a little high: room for the route text
constexpr int kStep = radar::px(4);                  // land dot spacing
constexpr int kK = kWinR / kStep + 1;                // lattice half-size
constexpr int kSide = 2 * kK + 1;
constexpr int kRoutePts = 48;
constexpr int kLatLines = 5;                         // -60..60 every 30
constexpr int kLatPts = 46;                          // -180..180 every 8
constexpr int kLonLines = 12;                        // every 30 degrees
constexpr int kLonPts = 19;                          // -90..90 every 10
constexpr int kGratPts = kLatLines * kLatPts + kLonLines * kLonPts;
constexpr int16_t kHidden = INT16_MIN;               // x of an unseen point

// Everything that only depends on the route, built once per route.
struct Cache {
  bool valid = false;
  float key[4] = {};
  float s0 = 0.0f;   // sin / cos of the latitude at the middle of the route
  float c0 = 1.0f;
  float lam0 = 0.0f; // longitude there (rad)
  float rg = 1.0f;   // globe radius on screen (px)
  bool land_on = true;  // short routes: just the route, no land
  uint8_t land[(kSide * kSide + 7) / 8] = {};
  int16_t route[kRoutePts + 1][2] = {};
  int16_t grat[kGratPts][2] = {};
};
Cache s_c;

// Per-frame values (the plane moves; the route doesn't).
struct Frame {
  bool ok = false;
  services::routes::Details det = {};
  char callsign[9] = "";
  uint16_t plane_color = 0;
  const uint8_t* flag = nullptr;
  bool plane_vis = false;
  int plane_x = 0;
  int plane_y = 0;
  int split = 0;     // route points up to here are "flown"
  bool edge = false; // plane off the visible disc: marker on the rim instead
  int edge_x = 0;
  int edge_y = 0;
  char dist[16] = "";
  int pct = -1;  // share of the route flown, 0-100; -1 when unknown
  // The plane drawn as a plane (not a dot), pointing along the route.
  bool plane_shape = false;
  SymbolKind plane_symbol = SymbolKind::kAirliner;
  float plane_heading = 0.0f;
  // Flags of the two airports' countries (null when unknown).
  const uint8_t* airport_flag[2] = {nullptr, nullptr};
};
Frame s_f;
int s_why = 0;  // when prepare() says no: see s_globe_note

/** Screen position of a point (radians); false when it is on the far side. */
bool project(float lat, float lon, int16_t* x, int16_t* y) {
  const float dl = lon - s_c.lam0;
  const float sl = sinf(lat);
  const float cl = cosf(lat);
  const float cd = cosf(dl);
  const float c = s_c.s0 * sl + s_c.c0 * cl * cd;
  if (c <= 0.0f) {
    *x = kHidden;
    *y = 0;
    return false;
  }
  *x = static_cast<int16_t>(lroundf(kCx + s_c.rg * cl * sinf(dl)));
  *y = static_cast<int16_t>(lroundf(kCy - s_c.rg * (s_c.c0 * sl - s_c.s0 * cl * cd)));
  return true;
}

/** Direction of a point from the globe centre (unit-sphere x right, y up),
 *  also for points on the far side. */
void rawXY(float lat, float lon, float* x, float* y) {
  const float dl = lon - s_c.lam0;
  const float sl = sinf(lat);
  const float cl = cosf(lat);
  *x = cl * sinf(dl);
  *y = s_c.c0 * sl - s_c.s0 * cl * cosf(dl);
}

/** Build the per-route cache. False when the two ends are the same place or
 *  opposite sides of the world. */
bool build(float la1, float lo1, float la2, float lo2) {
  const float p1 = la1 * kDeg2Rad, l1 = lo1 * kDeg2Rad;
  const float p2 = la2 * kDeg2Rad, l2 = lo2 * kDeg2Rad;
  const float ax = cosf(p1) * cosf(l1), ay = cosf(p1) * sinf(l1), az = sinf(p1);
  const float bx = cosf(p2) * cosf(l2), by = cosf(p2) * sinf(l2), bz = sinf(p2);
  const float dot = std::max(-1.0f, std::min(1.0f, ax * bx + ay * by + az * bz));
  const float d = acosf(dot);
  if (d < 0.005f || d > 3.10f) return false;
  const float sd = sinf(d);
  auto slerp = [&](float t, float* x, float* y, float* z) {
    const float a = sinf((1.0f - t) * d) / sd;
    const float b = sinf(t * d) / sd;
    *x = a * ax + b * bx;
    *y = a * ay + b * by;
    *z = a * az + b * bz;
  };

  float mx, my, mz;
  slerp(0.5f, &mx, &my, &mz);
  s_c.s0 = std::max(-1.0f, std::min(1.0f, mz));
  s_c.c0 = sqrtf(std::max(0.0f, 1.0f - s_c.s0 * s_c.s0));
  s_c.lam0 = atan2f(my, mx);
  // Zoom so the route fills a good part of the disc, never less than the
  // whole hemisphere and never so much that the land bitmap goes blocky.
  // Very short routes (under about 300 km) would be a speck on the globe, and
  // zoomed in that far the land bitmap goes blocky: show the route alone,
  // filling the disc, with no land or graticule. Anything longer keeps the
  // land, zoomed in until one bitmap cell is about one dot wide (past that
  // the dots merge into blobs).
  constexpr float kLandMinRad = 0.05f;
  constexpr float kLandMaxZoom = 5.0f;
  s_c.land_on = d >= kLandMinRad;
  const float fit = 0.8f / sinf(std::min(d * 0.5f, 1.2f));
  // Without land, leave room beyond the route ends for the airport codes.
  const float gr = s_c.land_on ? std::max(1.0f, std::min(kLandMaxZoom, fit))
                               : std::min(150.0f, fit * 0.7f);
  s_c.rg = kWinR * gr;

  // Land dots on a staggered lattice of screen positions.
  memset(s_c.land, 0, sizeof(s_c.land));
  const float lim = static_cast<float>(kWinR - 2) * (kWinR - 2);
  for (int iy = -kK; iy <= kK && s_c.land_on; ++iy) {
    for (int ix = -kK; ix <= kK; ++ix) {
      const float x = ix * kStep + ((iy & 1) ? kStep * 0.5f : 0.0f);
      const float y = static_cast<float>(iy * kStep);
      if (x * x + y * y > lim) continue;
      const float u = x / s_c.rg;
      const float w = -y / s_c.rg;
      const float r2 = u * u + w * w;
      if (r2 >= 1.0f) continue;
      const float z = sqrtf(1.0f - r2);
      const float lat = asinf(std::max(-1.0f, std::min(1.0f, z * s_c.s0 + w * s_c.c0)));
      const float lon = s_c.lam0 + atan2f(u, z * s_c.c0 - w * s_c.s0);
      if (data::land::isLand(lat * kRad2Deg, lon * kRad2Deg)) {
        const int cell = (iy + kK) * kSide + (ix + kK);
        s_c.land[cell >> 3] |= static_cast<uint8_t>(1u << (cell & 7));
      }
    }
  }

  for (int i = 0; i <= kRoutePts; ++i) {
    float x, y, z;
    slerp(static_cast<float>(i) / kRoutePts, &x, &y, &z);
    project(asinf(std::max(-1.0f, std::min(1.0f, z))), atan2f(y, x),
            &s_c.route[i][0], &s_c.route[i][1]);
  }

  int n = 0;
  for (int l = 0; l < kLatLines; ++l) {
    const float lat = (-60 + 30 * l) * kDeg2Rad;
    for (int i = 0; i < kLatPts; ++i, ++n) {
      project(lat, (-180 + 8 * i) * kDeg2Rad, &s_c.grat[n][0], &s_c.grat[n][1]);
    }
  }
  for (int l = 0; l < kLonLines; ++l) {
    const float lon = (-180 + 30 * l) * kDeg2Rad;
    for (int i = 0; i < kLonPts; ++i, ++n) {
      project((-90 + 10 * i) * kDeg2Rad, lon, &s_c.grat[n][0], &s_c.grat[n][1]);
    }
  }
  s_c.key[0] = la1;
  s_c.key[1] = lo1;
  s_c.key[2] = la2;
  s_c.key[3] = lo2;
  s_c.valid = true;
  return true;
}

/** Great-circle distance in km. */
float distanceKm(float la1, float lo1, float la2, float lo2) {
  const float p1 = la1 * kDeg2Rad, p2 = la2 * kDeg2Rad;
  const float dp = p2 - p1, dl = (lo2 - lo1) * kDeg2Rad;
  const float a = sinf(dp / 2) * sinf(dp / 2) +
                  cosf(p1) * cosf(p2) * sinf(dl / 2) * sinf(dl / 2);
  return 12742.0f * asinf(std::min(1.0f, sqrtf(a)));
}

/** Once per frame: details, route cache, plane position. True when the
 *  globe can be drawn for this plane. */
bool prepare(const services::adsb::Aircraft& p, unsigned long base_ms) {
  s_f.ok = false;
  s_why = 2;
  if (!looksLikeAirlineCallsign(p)) return false;
  const services::routes::DetailState st = services::routes::details(p.callsign, &s_f.det);
  if (st == services::routes::DetailState::kPending ||
      st == services::routes::DetailState::kNone) {
    s_why = 1;
    return false;
  }
  if (st != services::routes::DetailState::kFound || !s_f.det.has_coords) {
    return false;
  }
  const services::routes::Details& d = s_f.det;
  if (routeMismatch(p, d, base_ms)) {
    s_why = 4;  // the route found belongs to another flight
    return false;
  }
  if (strcmp(d.from_code, d.to_code) == 0) {
    s_why = 3;  // leaves from and returns to the same airport
    return false;
  }
  const float key[4] = {d.from_lat, d.from_lon, d.to_lat, d.to_lon};
  if (!s_c.valid || memcmp(key, s_c.key, sizeof(key)) != 0) {
    s_c.valid = false;
    if (!build(d.from_lat, d.from_lon, d.to_lat, d.to_lon)) {
      s_why = 5;  // two airports too close together to draw
      return false;
    }
  }

  strncpy(s_f.callsign, p.callsign, sizeof(s_f.callsign) - 1);
  s_f.callsign[sizeof(s_f.callsign) - 1] = '\0';
  s_f.plane_color = aircraftColor(p);
  s_f.flag = flags::flagForHex(p.hex);
#if defined(BOARD_L)
  // Half-size flags are too small to read on the 240 px screen, so only the L draws them.
  s_f.airport_flag[0] = flags::flagForCountry(d.from_country);
  s_f.airport_flag[1] = flags::flagForCountry(d.to_country);
#endif
  // Helicopters keep the dot: there's no sensible way to point a rotor along the route.
  const SymbolKind kind = symbolFor(p);
  s_f.plane_symbol = isPlaneKind(kind) ? kind : SymbolKind::kAirliner;

  float lat = 0.0f;
  float lon = 0.0f;
  extrapolatedLatLon(p, base_ms, &lat, &lon);
  int16_t x = 0, y = 0;
  s_f.plane_vis = project(lat * kDeg2Rad, lon * kDeg2Rad, &x, &y);
  s_f.plane_x = x;
  s_f.plane_y = y;
  const int dx0 = x - kCx, dy0 = y - kCy;
  if (dx0 * dx0 + dy0 * dy0 > kWinR * kWinR) s_f.plane_vis = false;
  s_f.edge = false;
  if (!s_f.plane_vis) {
    // Behind the globe or off its edge: show which way it went.
    float rx, ry;
    rawXY(lat * kDeg2Rad, lon * kDeg2Rad, &rx, &ry);
    float len = sqrtf(rx * rx + ry * ry);
    if (len < 1e-4f) {
      rx = 0.0f;
      ry = -1.0f;
      len = 1.0f;
    }
    const float r = static_cast<float>(kWinR - radar::px(3));
    s_f.edge_x = kCx + static_cast<int>(lroundf(rx / len * r));
    s_f.edge_y = kCy - static_cast<int>(lroundf(ry / len * r));
    s_f.edge = true;
  }

  // Flown part of the route: up to the route point nearest the plane.
  s_f.split = 0;
  if (s_f.plane_vis) {
    long best = LONG_MAX;
    for (int i = 0; i <= kRoutePts; ++i) {
      if (s_c.route[i][0] == kHidden) continue;
      const long ex = s_c.route[i][0] - x, ey = s_c.route[i][1] - y;
      if (ex * ex + ey * ey < best) {
        best = ex * ex + ey * ey;
        s_f.split = i;
      }
    }
  }

  // Sit the marker ON the route line: the plane's real position is a little
  // off the great circle (and the extrapolated point moves in between route
  // updates), so snap it to the nearest point of the segments either side of
  // the split, and point the arrow along that segment.
  s_f.plane_shape = false;
  if (s_f.plane_vis) {
    float best_d = 1e30f;
    for (int i = std::max(0, s_f.split - 1); i <= std::min(s_f.split, kRoutePts - 1); ++i) {
      const int16_t* r0 = s_c.route[i];
      const int16_t* r1 = s_c.route[i + 1];
      if (r0[0] == kHidden || r1[0] == kHidden) continue;
      const float sx = static_cast<float>(r1[0] - r0[0]);
      const float sy = static_cast<float>(r1[1] - r0[1]);
      const float len2 = sx * sx + sy * sy;
      if (len2 < 1.0f) continue;
      float t = (static_cast<float>(x - r0[0]) * sx + static_cast<float>(y - r0[1]) * sy) / len2;
      t = std::max(0.0f, std::min(1.0f, t));
      const float qx = r0[0] + t * sx;
      const float qy = r0[1] + t * sy;
      const float d2 = (qx - x) * (qx - x) + (qy - y) * (qy - y);
      if (d2 < best_d) {
        best_d = d2;
        s_f.plane_x = static_cast<int>(lroundf(qx));
        s_f.plane_y = static_cast<int>(lroundf(qy));
        s_f.plane_heading = atan2f(sx, -sy) * kRad2Deg;
        s_f.plane_shape = true;
      }
    }
  }

  char dist[12];
  radar::formatDistance(distanceKm(lat, lon, d.to_lat, d.to_lon), dist, sizeof(dist));
  snprintf(s_f.dist, sizeof(s_f.dist), "%s", dist);
  {
    const float flown = distanceKm(d.from_lat, d.from_lon, lat, lon);
    const float left = distanceKm(lat, lon, d.to_lat, d.to_lon);
    const float total = flown + left;
    s_f.pct = total > 50.0f
                  ? std::max(0, std::min(100, static_cast<int>(lroundf(100.0f * flown / total))))
                  : -1;
  }
  s_f.ok = true;
  return true;
}

/** Rows of the screen the current strip covers (everything when drawing
 *  straight to the panel). Lets paint() skip what can't show in this strip. */
void stripRange(int* top, int* bottom) {
  if (s_draw == &s_frame) {
    *top = s_frame.top();
    *bottom = *top + s_frame.rows();
  } else {
    *top = 0;
    *bottom = radar::kSize;
  }
}

/** A line clipped to the globe disc (so nothing spills past the rim). */
void clippedLine(int x0, int y0, int x1, int y1, uint16_t color, float half_width) {
  {
    int st, sb;
    stripRange(&st, &sb);
    if (std::max(y0, y1) < st - 4 || std::min(y0, y1) > sb + 4) return;
  }
  const float R = static_cast<float>(kWinR - 1);
  const float fx = static_cast<float>(x0 - kCx), fy = static_cast<float>(y0 - kCy);
  const float dx = static_cast<float>(x1 - x0), dy = static_cast<float>(y1 - y0);
  const float c0 = fx * fx + fy * fy - R * R;
  const float ex = static_cast<float>(x1 - kCx), ey = static_cast<float>(y1 - kCy);
  const float c1 = ex * ex + ey * ey - R * R;
  float ta = 0.0f, tb = 1.0f;
  if (c0 > 0.0f || c1 > 0.0f) {
    const float a = dx * dx + dy * dy;
    if (a < 0.5f) return;
    const float b = 2.0f * (fx * dx + fy * dy);
    const float disc = b * b - 4.0f * a * c0;
    if (disc < 0.0f) return;
    const float s = sqrtf(disc);
    ta = std::max(0.0f, (-b - s) / (2.0f * a));
    tb = std::min(1.0f, (-b + s) / (2.0f * a));
    if (ta >= tb) return;
  }
  const int ax = x0 + static_cast<int>(lroundf(dx * ta));
  const int ay = y0 + static_cast<int>(lroundf(dy * ta));
  const int bx = x0 + static_cast<int>(lroundf(dx * tb));
  const int by = y0 + static_cast<int>(lroundf(dy * tb));
  if (half_width > 0.0f) {
    s_draw->drawWideLine(ax, ay, bx, by, half_width, color);
  } else {
    s_draw->drawLine(ax, ay, bx, by, color);
  }
}

/** Width of the round screen at row y, less a margin. */
int chordAt(int y, int margin) {
  const float r = radar::kSize / 2.0f - margin;
  const float dy = static_cast<float>(y - radar::kCenterY);
  const float h = r * r - dy * dy;
  return h <= 0.0f ? 0 : static_cast<int>(2.0f * sqrtf(h));
}

/** One strip's worth of the globe screen. */
void paint() {
  using radar::px;
  const uint16_t bg = radar::kColorBackground;
  const uint16_t land_col = config::rgb565(63, 122, 160);
  const uint16_t ocean_col = config::rgb565(11, 29, 46);
  const uint16_t grat_col = config::kUiLine;
  s_draw->fillScreen(bg);
  s_draw->fillCircle(kCx, kCy, kWinR, ocean_col);

  // Land.
  const int dot = std::max(2, px(2));  // about half the dot spacing
  int strip_top, strip_bottom;
  stripRange(&strip_top, &strip_bottom);
  const int iy0 = std::max(-kK, (strip_top - dot - kCy) / kStep - 1);
  const int iy1 = std::min(kK, (strip_bottom + dot - kCy) / kStep + 1);
  for (int iy = iy0; iy <= iy1 && s_c.land_on; ++iy) {
    for (int ix = -kK; ix <= kK; ++ix) {
      const int cell = (iy + kK) * kSide + (ix + kK);
      if (!(s_c.land[cell >> 3] & (1u << (cell & 7)))) continue;
      const int x = kCx + ix * kStep + ((iy & 1) ? kStep / 2 : 0);
      const int y = kCy + iy * kStep;
      s_draw->fillRect(x - dot / 2, y - dot / 2, dot, dot, land_col);
    }
  }

  // Graticule.
  int n = 0;
  for (int l = 0; l < kLatLines + kLonLines && s_c.land_on; ++l) {
    const int pts = l < kLatLines ? kLatPts : kLonPts;
    for (int i = 1; i < pts; ++i) {
      const int16_t* a = s_c.grat[n + i - 1];
      const int16_t* b = s_c.grat[n + i];
      if (a[0] != kHidden && b[0] != kHidden) {
        clippedLine(a[0], a[1], b[0], b[1], grat_col, 0.0f);
      }
    }
    n += pts;
  }
  drawSmoothRing(kCx, kCy, kWinR, std::max(0.5f, radar::px(1) / 2.0f),
                 config::kUiRing);  // same weight as the rings

  // Route: dotted ahead of the plane, solid behind it.
  for (int i = 0; i < kRoutePts; ++i) {
    const int16_t* a = s_c.route[i];
    const int16_t* b = s_c.route[i + 1];
    if (a[0] == kHidden || b[0] == kHidden) continue;
    if (i < s_f.split) {
      clippedLine(a[0], a[1], b[0], b[1], radar::kColorRoute, radar::pxf(1.4f));
    } else if (((i / 2) & 1) == 0) {
      clippedLine(a[0], a[1], b[0], b[1], radar::kColorRoute, radar::pxf(0.7f));
    }
  }

  // Airports: a ring each, with its code on the far side from the route.
  initTagLabelMetrics();
  applyTagStyle();
  const int lh = s_draw->fontHeight();
  s_draw->setTextDatum(textdatum_t::middle_center);
  s_draw->setTextColor(radar::kColorLabel);
  const int16_t* ends[2] = {s_c.route[0], s_c.route[kRoutePts]};
  const int16_t* others[2] = {s_c.route[kRoutePts], s_c.route[0]};
  const char* codes[2] = {s_f.det.from_code, s_f.det.to_code};
  for (int e = 0; e < 2; ++e) {
    if (ends[e][0] == kHidden) continue;
    const int x = ends[e][0];
    const int y = ends[e][1];
    const int r = px(5);
    s_draw->fillCircle(x, y, r, radar::kColorLabel);
    s_draw->fillCircle(x, y, std::max(1, r - px(2)), ocean_col);
  }

  // The plane.
  if (s_f.plane_vis) {
    if (s_f.plane_shape) {
      // A small arrow on the route line, with a slightly larger black copy
      // underneath as an outline.
      drawHeadingTriangle(s_f.plane_x, s_f.plane_y, s_f.plane_heading, TFT_BLACK, 1.2f);
      drawHeadingTriangle(s_f.plane_x, s_f.plane_y, s_f.plane_heading, s_f.plane_color,
                          0.95f);
    } else {
      s_draw->fillCircle(s_f.plane_x, s_f.plane_y, px(5), TFT_BLACK);
      s_draw->fillCircle(s_f.plane_x, s_f.plane_y, px(4), s_f.plane_color);
    }
  } else if (s_f.edge) {
    s_draw->fillCircle(s_f.edge_x, s_f.edge_y, px(4), TFT_BLACK);
    s_draw->fillCircle(s_f.edge_x, s_f.edge_y, px(3), s_f.plane_color);
  }

  // Airport codes last, on the far side of each ring from the route.
  for (int e = 0; e < 2; ++e) {
    if (ends[e][0] == kHidden) continue;
    const float vx = static_cast<float>(ends[e][0] - (others[e][0] == kHidden ? kCx : others[e][0]));
    const float vy = static_cast<float>(ends[e][1] - (others[e][0] == kHidden ? kCy : others[e][1]));
    const float len = std::max(1.0f, sqrtf(vx * vx + vy * vy));
    // Push the code out by half its own size plus the ring, so its edge clears
    // the ring whichever way the route leaves (a fixed distance let the
    // ring clip wide codes sitting to the side).
    const float ux = vx / len;
    const float uy = vy / len;
    const int half_cw = s_draw->textWidth(codes[e]) / 2;
    const int ring = px(5) + px(3);
    int lx = ends[e][0] + static_cast<int>(lroundf(ux * (half_cw + ring)));
    int ly = ends[e][1] + static_cast<int>(lroundf(uy * (lh / 2 + ring)));
    // Keep the code out of the callsign header above and the route text
    // below: an airport near the top or bottom of the globe would otherwise
    // be drawn on top of them.
    // The flag goes on the far side of the code from its ring (below a code
    // that sits under the ring, else above), so it never covers the airport.
    constexpr int kSmallFlagW = flags::kFlagW / 2;
    constexpr int kSmallFlagH = flags::kFlagH / 2;
    const bool has_flag = s_f.airport_flag[e] != nullptr;
    const bool flag_below = has_flag && ly > ends[e][1] + lh / 4;
    const int flag_room = has_flag ? kSmallFlagH + px(6) : 0;
    const int y_min = radar::kSize * 140 / 1000 + px(18) + lh / 2 +
                      (flag_below ? 0 : flag_room);
    const int y_max = radar::kSize * 840 / 1000 - lh - px(2) -
                      (flag_below ? flag_room : 0);
    if (y_min < y_max && (ly < y_min || ly > y_max)) {
      ly = std::max(y_min, std::min(y_max, ly));
      // Pushed back over its own ring? Move it sideways, away from the route.
      const int half_w = s_draw->textWidth(codes[e]) / 2;
      const int reach = half_w + px(5) + px(4);
      if (std::abs(lx - ends[e][0]) < reach && std::abs(ly - ends[e][1]) < lh / 2 + px(5)) {
        lx = ends[e][0] + (vx >= 0.0f ? reach : -reach);
      }
    }
    s_draw->drawString(codes[e], lx, ly);
    if (has_flag) {
      // The airport's country flag at half size (every other pixel).
      lgfx::rgb332_t small[kSmallFlagW * kSmallFlagH];
      const lgfx::rgb332_t* full = reinterpret_cast<const lgfx::rgb332_t*>(s_f.airport_flag[e]);
      for (int j = 0; j < kSmallFlagH; ++j) {
        for (int i = 0; i < kSmallFlagW; ++i) {
          small[j * kSmallFlagW + i] = full[(2 * j) * flags::kFlagW + 2 * i];
        }
      }
      const int fx = lx - kSmallFlagW / 2;
      // Clear of the code with a gap: the frame is drawn 1 px outside the flag.
      const int fy = ly > ends[e][1] + lh / 4 ? ly + lh / 2 + px(4)
                                              : ly - lh / 2 - px(4) - kSmallFlagH;
      s_draw->pushImage(fx, fy, kSmallFlagW, kSmallFlagH, small);
      s_draw->drawRect(fx - 1, fy - 1, kSmallFlagW + 2, kSmallFlagH + 2,
                       panelColor(70, 80, 90));
    }
  }

  // Header: flag and callsign, as on the info card. The top of a round screen
  // is narrow, so try the callsign in the big font with the flag, then in the
  // smaller font with the flag, and only then drop the flag.
  {
    const int y = radar::kSize * 140 / 1000;
    const int gap = px(6);
    const int avail = chordAt(y - std::max(px(9), flags::kFlagH / 2 + 1), px(2));
    const lgfx::GFXfont* font = &fonts::FreeSansBold12pt7b;
    int call_w = crispTextWidth(s_f.callsign, font);
    bool show_flag = s_f.flag != nullptr;
    if (show_flag && flags::kFlagW + gap + call_w > avail) {
      const lgfx::GFXfont* small = &fonts::FreeSansBold9pt7b;
      const int small_w = crispTextWidth(s_f.callsign, small);
      if (flags::kFlagW + gap + small_w <= avail) {
        font = small;
        call_w = small_w;
      } else {
        show_flag = false;
      }
    }
    const int badge_w = show_flag ? flags::kFlagW + gap : 0;
    int x = radar::kCenterX - (badge_w + call_w) / 2;
    if (show_flag) {
      const int fy = y - flags::kFlagH / 2;
      s_draw->pushImage(x, fy, flags::kFlagW, flags::kFlagH,
                        reinterpret_cast<const lgfx::rgb332_t*>(s_f.flag));
      s_draw->drawRect(x - 1, fy - 1, flags::kFlagW + 2, flags::kFlagH + 2,
                       panelColor(70, 80, 90));
      x += badge_w;
    }
    drawCrispText(s_f.callsign, font, radar::kColorLabel, x + call_w / 2, y);
  }

  // Route text: cities when they fit, else airport codes (as on the card).
  {
    initTagLabelMetrics();
    applyTagStyle();
    const int y = radar::kSize * 840 / 1000;
    const int arrow_w = px(18);
    const int w = chordAt(y, px(8));
    const services::routes::Details& d = s_f.det;
    const char* from = d.from_city[0] != '\0' ? d.from_city : d.from_code;
    const char* to = d.to_city[0] != '\0' ? d.to_city : d.to_code;
    if (s_draw->textWidth(from) + s_draw->textWidth(to) + arrow_w > w) {
      from = d.from_code;
      to = d.to_code;
    }
    const int fw = s_draw->textWidth(from);
    const int tw = s_draw->textWidth(to);
    if (fw + tw + arrow_w <= w) {
      int rx = radar::kCenterX - (fw + tw + arrow_w) / 2;
      s_draw->setTextDatum(textdatum_t::middle_left);
      s_draw->setTextColor(radar::kColorRoute, bg);
      s_draw->drawString(from, rx, y);
      rx += fw;
      drawRightArrow(rx + px(4), rx + arrow_w - px(4), y, radar::kColorRoute);
      s_draw->drawString(to, rx + arrow_w, y);
    }

    // Distance left.
    char line[32];
    const int y2 = radar::kSize * 905 / 1000;
    const int line_w = chordAt(y2 + lh / 2, px(6));
    if (s_f.pct >= 0) {
      snprintf(line, sizeof(line), "%s, %d%%", s_f.dist, s_f.pct);
    } else {
      snprintf(line, sizeof(line), "%s to go", s_f.dist);
    }
    if (s_draw->textWidth(line) > line_w) {
      snprintf(line, sizeof(line), "%s to go", s_f.dist);
    }
    if (s_draw->textWidth(line) > line_w) {
      snprintf(line, sizeof(line), "%s", s_f.dist);
    }
    if (s_draw->textWidth(line) <= chordAt(y2 + lh / 2, px(6))) {
      s_draw->setTextDatum(textdatum_t::middle_center);
      s_draw->setTextColor(config::kUiDim, bg);
      s_draw->drawString(line, radar::kCenterX, y2);
    }
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

}  // namespace globe

/** Draw the globe screen for the highlighted plane instead of the radar.
 *  False (nothing drawn) when its route isn't known yet. */
bool drawRouteGlobe(const services::adsb::Aircraft& plane, unsigned long base_ms) {
  if (s_first_pass) globe::prepare(plane, base_ms);
  if (!globe::s_f.ok) return false;
  globe::paint();
  return true;
}

/** The highlighted plane's page on adsb.lol as a QR code, on a white card with
 *  rounded corners like the settings address screen, under the same flag and
 *  callsign header as the globe. */
void drawPlaneQr() {
  using radar::px;
  const uint16_t bg = radar::kColorBackground;
  s_draw->fillScreen(bg);

  {
    const int y = radar::kSize * 140 / 1000;
    const int gap = px(6);
    const int avail = globe::chordAt(y - std::max(px(9), flags::kFlagH / 2 + 1), px(2));
    const uint8_t* flag = flags::flagForHex(s_qr_hex);
    const lgfx::GFXfont* font = &fonts::FreeSansBold12pt7b;
    int call_w = crispTextWidth(s_qr_call, font);
    bool show_flag = flag != nullptr;
    if (show_flag && flags::kFlagW + gap + call_w > avail) {
      const lgfx::GFXfont* small = &fonts::FreeSansBold9pt7b;
      const int small_w = crispTextWidth(s_qr_call, small);
      if (flags::kFlagW + gap + small_w <= avail) {
        font = small;
        call_w = small_w;
      } else {
        show_flag = false;
      }
    }
    const int badge_w = show_flag ? flags::kFlagW + gap : 0;
    int x = radar::kCenterX - (badge_w + call_w) / 2;
    if (show_flag) {
      const int fy = y - flags::kFlagH / 2;
      s_draw->pushImage(x, fy, flags::kFlagW, flags::kFlagH,
                        reinterpret_cast<const lgfx::rgb332_t*>(flag));
      s_draw->drawRect(x - 1, fy - 1, flags::kFlagW + 2, flags::kFlagH + 2,
                       panelColor(70, 80, 90));
      x += badge_w;
    }
    drawCrispText(s_qr_call, font, radar::kColorLabel, x + call_w / 2, y);
  }

  // Version 3 is 29 squares across; a whole number of pixels each.
  char url[40];
  snprintf(url, sizeof(url), "https://adsb.lol/?icao=%s", s_qr_hex);
  const int mod = std::max(3, px(4));
  const int inner = 29 * mod;
  const int pad = px(8);
  const int card = inner + 2 * pad;
  const int card_x = radar::kCenterX - card / 2;
  const int card_y = radar::kSize / 2 - card / 2;
  s_draw->fillRoundRect(card_x, card_y, card, card, card * 11 / 100, 0xFFFF);
  s_draw->qrcode(url, card_x + pad, card_y + pad, inner, 3, false);

  initTagLabelMetrics();
  applyTagStyle();
  const int lh = s_draw->fontHeight();
  s_draw->setTextDatum(textdatum_t::middle_center);
  const int y1 = radar::kSize * 840 / 1000;
  const int y2 = radar::kSize * 905 / 1000;
  if (s_draw->textWidth("Scan for details") <= globe::chordAt(y1 + lh / 2, px(6))) {
    s_draw->setTextColor(radar::kColorRoute, bg);
    s_draw->drawString("Scan for details", radar::kCenterX, y1);
  }
  if (s_draw->textWidth("Tap to go back") <= globe::chordAt(y2 + lh / 2, px(6))) {
    s_draw->setTextColor(config::kUiDim, bg);
    s_draw->drawString("Tap to go back", radar::kCenterX, y2);
  }
  s_draw->setTextDatum(textdatum_t::top_left);
}

void drawAircraft() {
  s_globe_shown = false;
  initLabelMetrics();
  const radar::Settings& opts = radar::settings();

  // Snapshot under the adsb lock (the fetch may run on another thread),
  // once per frame; later strips reuse it.
  services::adsb::Aircraft* planes = services::adsb::loopScratch();
  static unsigned long base_ms = 0;
  static size_t n = 0;
  if (s_first_pass) {
    n = services::adsb::snapshotAircraft(planes, services::adsb::kMaxAircraft,
                                         &base_ms);
    // No fix for a while (feed or network down): show an empty scope rather
    // than planes dead-reckoned further and further from where they are.
    static bool s_stale_logged = false;
    const bool stale = base_ms != 0 &&
                       static_cast<long>(millis() - base_ms) >
                           static_cast<long>(config::kAdsbStaleAfterMs);
    s_feed_stale = stale;
    s_data_ms = base_ms;
    if (stale) {
      n = 0;
      if (!s_stale_logged) {
        Serial.printf("adsb: no fresh data for %lu s, showing the clock\n",
                      static_cast<unsigned long>((millis() - base_ms) / 1000UL));
        s_stale_logged = true;
      }
    } else {
      s_stale_logged = false;
    }
    // Location not set: the radar would be centred on the default place, so
    // show no planes at all (and raise no alerts) until it is set.
    if (services::location::isFactoryDefault()) n = 0;
    checkAlerts(planes, n);
    updateTrails(planes, n, base_ms);
  }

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
        Serial.printf("Overhead: %s %ld ft\n", planes[i].callsign,
                      static_cast<long>(planes[i].alt_ft));
      }
    }

    if (isInsideOuterRingKm(dist_km)) {
      int x = 0;
      int y = 0;
      kmToScreen(dx_km, dy_km, &x, &y);
      items[draw_count].index = static_cast<uint8_t>(i);
      items[draw_count].x = static_cast<int16_t>(x);
      items[draw_count].y = static_cast<int16_t>(y);
      items[draw_count].dist_sq = distSqFromCenter(x, y);
      ++draw_count;
      continue;
    }

    int dot_x = 0;
    int dot_y = 0;
    if (!beyondRingEdgeDot(dx_km, dy_km, dist_km, &dot_x, &dot_y)) {
      continue;
    }
    dots[dot_count].x = static_cast<int16_t>(dot_x);
    dots[dot_count].y = static_cast<int16_t>(dot_y);
    dots[dot_count].dist_sq = distSqFromCenter(dot_x, dot_y);
    dots[dot_count].color = aircraftColor(planes[i]);
    ++dot_count;
  }

  sortBeyondDotsFarFirst(dots, dot_count);
  if (opts.edge_dots) {
    for (size_t d = 0; d < dot_count; ++d) {
      drawBeyondRingDot(dots[d].x, dots[d].y, dots[d].color);
    }
  }

  static bool s_clock_logged = false;
  const bool location_unset = services::location::isFactoryDefault();
  s_idle_fade = !location_unset && draw_count == 0 && opts.idle_clock &&
                !s_info_active;
  if (location_unset) {
    drawLocationNotSet();
  } else if (draw_count == 0 && opts.idle_clock && !s_info_active) {
    // Say why, once per episode: no planes in the feed at all, or planes only
    // outside the current range ring (the screen shows the clock either way).
    if (!s_clock_logged) {
      Serial.printf("clock: %u in feed, 0 inside the %.0f km ring (%u beyond it)\n",
                    static_cast<unsigned>(n), radar::rangeCurrent().outer_km,
                    static_cast<unsigned>(dot_count));
      s_clock_logged = true;
    }
    drawIdleClock();
  } else if (draw_count > 0) {
    s_clock_logged = false;
  }
  if (overhead) {
    drawOverheadPulse();
  }

  sortDrawItemsFarFirst(items, draw_count);

  // Plane info mode: pick the highlighted plane once per frame (nearest
  // first; a tap moves one step further out, and past the last one the mode
  // ends).
  if (s_first_pass && s_info_active) {
    int rank = -1;  // current plane's place, 0 = nearest
    for (size_t k = 0; k < draw_count; ++k) {
      const size_t i = items[draw_count - 1 - k].index;
      if (strncmp(planes[i].hex, s_info_hex, sizeof(s_info_hex)) == 0) {
        rank = static_cast<int>(k);
        break;
      }
    }
    if (rank < 0 && s_info_hex[0] != '\0' && draw_count > 0 && !s_info_step) {
      // The plane being shown has left the screen: say so before the card
      // jumps to the nearest one.
      snprintf(s_range_toast_l1, sizeof(s_range_toast_l1), "Plane left");
      s_range_toast[0] = '\0';
      s_range_toast_warn = true;
      s_range_toast_wait_data = false;
      s_range_toast_until_ms = millis() + 1500;
    }
    int want = rank < 0 ? 0 : rank + (s_info_step ? 1 : 0);
    if (s_info_step && (draw_count == 0 ||
                        (rank >= 0 && want >= static_cast<int>(draw_count)))) {
      // Stepped past the furthest plane, or tapped while "No planes on
      // screen" is showing: back to the radar (it used to stay stuck there
      // until the idle timeout).
      s_info_active = false;
      snprintf(s_range_toast_l1, sizeof(s_range_toast_l1), "Radar");
      s_range_toast[0] = '\0';
      s_range_toast_warn = false;
      s_range_toast_wait_data = false;
      s_range_toast_until_ms = millis() + 1000;
    }
    s_info_step = false;
    s_info_index = -1;
    if (s_info_active && draw_count > 0) {
      want = std::min(want, static_cast<int>(draw_count) - 1);
      s_info_index = items[draw_count - 1 - want].index;
      memcpy(s_info_hex, planes[s_info_index].hex, sizeof(s_info_hex));
      s_info_pos = want + 1;
      s_info_total = static_cast<int>(draw_count);
    } else {
      s_info_pos = 0;
      s_info_total = 0;
    }
  }

  // Auto label cycling (Labels setting): every few seconds the label moves to
  // the next plane, nearest first, and round again. Off while plane info is up.
  int spot_item = -1;
  if (opts.auto_info > 0 && !s_info_active && draw_count > 0) {
    int cur = -1;  // the labelled plane's place in the item list
    for (size_t d = 0; d < draw_count; ++d) {
      if (strncmp(planes[items[d].index].hex, s_spot_hex, sizeof(s_spot_hex)) == 0) {
        cur = static_cast<int>(d);
        break;
      }
    }
    const unsigned long now = millis();
    if (s_first_pass && (cur < 0 || static_cast<long>(now - s_spot_next_ms) >= 0)) {
      // Items are far-first, so the next one out is the one before.
      cur = cur < 0 ? static_cast<int>(draw_count) - 1
                    : (cur == 0 ? static_cast<int>(draw_count) - 1 : cur - 1);
      memcpy(s_spot_hex, planes[items[cur].index].hex, sizeof(s_spot_hex));
      s_spot_next_ms = now + static_cast<unsigned long>(opts.auto_info) * 1000UL;
    }
    spot_item = cur;
  }

  // Held-button globe view: replaces the radar while the route is known.
  if (s_first_pass) s_globe_note = 0;
  // The QR screen takes the plane it was opened for, so it stays put if that
  // plane flies out of range while the code is up.
  if (s_info_active && s_qr_wanted) {
    if (!s_qr_have && s_info_index >= 0) {
      memcpy(s_qr_hex, planes[s_info_index].hex, sizeof(s_qr_hex));
      strncpy(s_qr_call, planes[s_info_index].callsign, sizeof(s_qr_call) - 1);
      s_qr_call[sizeof(s_qr_call) - 1] = '\0';
      s_qr_have = true;
    }
    if (s_qr_have) {
      drawPlaneQr();
      s_globe_shown = true;
      return;
    }
  }
  if (s_info_active && s_globe_wanted && s_info_index >= 0) {
    if (drawRouteGlobe(planes[s_info_index], base_ms)) {
      s_globe_shown = true;
      return;
    }
    s_globe_note = globe::s_why;  // say why, on top of the radar
  }

  // The nearest aircraft gets the focus brackets (items are sorted far-first),
  // or the highlighted one in plane info mode.
  int focus_item =
      (opts.focus && draw_count > 0) ? static_cast<int>(draw_count - 1) : -1;
  int info_y = radar::kCenterY;
  if (s_info_active) {
    focus_item = -1;
    for (size_t d = 0; d < draw_count; ++d) {
      if (static_cast<int>(items[d].index) == s_info_index) {
        focus_item = static_cast<int>(d);
        info_y = items[d].y;
      }
    }
  }

  // Plane info mode: every plane but the highlighted one is drawn as a dim
  // grey symbol with no label, line or ring, so the one you're reading about
  // stands out.
  const bool dim_others = s_info_active && focus_item >= 0;
  auto dimmed = [&](size_t d) {
    return dim_others && static_cast<int>(d) != focus_item &&
           !(planes[items[d].index].emergency && opts.emergency);  // never hide an emergency
  };

  if (opts.trails) {
    for (size_t d = 0; d < draw_count; ++d) {
      if (dimmed(d)) continue;
      drawTrail(planes[items[d].index], items[d].x, items[d].y);
    }
  }

  if (dim_others) {
    const uint16_t dim = panelColor(70, 80, 92);
    for (size_t d = 0; d < draw_count; ++d) {
      if (!dimmed(d)) continue;
      const size_t i = items[d].index;
      drawAircraftSymbol(items[d].x, items[d].y,
                         radar::screenHeadingDeg(planes[i].nose_deg +
                                                 predictedTurnDeg(planes[i], base_ms)),
                         dim,
                         symbolFor(planes[i]));
    }
  }

  const bool blink_on = (millis() / 500UL) % 2UL == 0;
  for (size_t d = 0; d < draw_count; ++d) {
    if (dimmed(d)) continue;
    const size_t i = items[d].index;
    const int x = items[d].x;
    const int y = items[d].y;
    const float turned = predictedTurnDeg(planes[i], base_ms);
    const float nose = radar::screenHeadingDeg(planes[i].nose_deg + turned);
    const float track = radar::screenHeadingDeg(planes[i].track_deg + turned);
    const SymbolKind kind = symbolFor(planes[i]);
    const bool emergency = planes[i].emergency && opts.emergency;
    if (opts.track_lines) {
      drawSpeedVector(x, y, nose, track, planes[i].gs_knots,
                      radar::kColorTrackVector, symbolScale(kind));
    }
    if (!emergency || blink_on) {
      drawAircraftSymbol(x, y, nose, aircraftColor(planes[i]), kind);
    }
    if (emergency && blink_on) {
      drawSmoothRing(x, y, radar::kMilitaryRingRadiusPx + radar::px(2) + radar::px(1) / 2,
                     radar::pxf(1.1f), radar::kColorEmergency);
    } else if (isWatched(planes[i]) || showAsMilitary(planes[i])) {
      drawSmoothRing(x, y, radar::kMilitaryRingRadiusPx + radar::px(1) / 2,
                     radar::pxf(0.9f),
                     isWatched(planes[i]) ? radar::kColorWatch
                                          : radar::kColorMilitary);
    }
    if (static_cast<int>(d) == focus_item) {
      drawFocusBrackets(x, y);
    }
  }
  // Items are sorted far-first; label nearest-first so the nearest planes
  // claim the clearest spots.
  const size_t label_n = opts.label_count;
  const bool no_labels = opts.label_count == radar::kNoLabels;
  resetPlacedTags();
  for (size_t k = 0; k < draw_count; ++k) {
    const size_t d = draw_count - 1 - k;
    const size_t i = items[d].index;
    const bool focused = static_cast<int>(d) == focus_item;
    if (dimmed(d)) continue;
    const size_t rank = k;  // 0 = nearest
    const bool emergency = planes[i].emergency && opts.emergency;
    if (spot_item >= 0) {
      // Auto label cycling: only the plane it's on (and emergencies) get one.
      if (static_cast<int>(d) != spot_item && !emergency) continue;
    } else if (no_labels) {
      if (!emergency) continue;  // symbols only, but never hide an emergency
    } else {
      const bool alert =
          emergency || isWatched(planes[i]) || showAsMilitary(planes[i]);
      if (label_n != 0 && rank >= label_n && !focused && !alert) continue;
    }
    drawAircraftTag(items[d].x, items[d].y, planes[i], focused);
  }
  if (s_info_active) {
    drawInfoCard(planes, base_ms, info_y);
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
  // The letter's anchor moves round with the rotation adjustment.
  radar::rotateScreenPoint(radar::kCenterX, radar::kCenterY, &x, &y);
  applyCardinalStyle();
  // Left out when an aircraft tag sits on it (the tags are placed by now).
  {
    const int w = s_draw->textWidth(text);
    const int h = s_draw->fontHeight();
    const bool mid_y = datum == textdatum_t::middle_left || datum == textdatum_t::middle_right;
    const int x0 = datum == textdatum_t::middle_left    ? x
                   : datum == textdatum_t::middle_right ? x - w
                                                        : x - w / 2;
    const int y0 = mid_y ? y - h / 2 : (datum == textdatum_t::bottom_center ? y - h : y);
    if (placedOverlap({x0, y0, x0 + w, y0 + h}) > 0) return;
  }
  s_draw->setTextDatum(datum);
  s_draw->setTextColor(config::kTextOnBlack, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

void drawScaleLabelWithBackground(const char* text, int x, int y) {
  applyScaleStyle();
  s_draw->setTextDatum(textdatum_t::middle_right);

  const int tw = s_draw->textWidth(text);
  const int th = s_draw->fontHeight();
  constexpr int kPadX = radar::px(3);
  constexpr int kPadY = radar::px(2);

  const int left = x - tw - kPadX;
  const int top = y - th / 2 - kPadY;

  s_draw->fillRect(left, top, tw + kPadX * 2, th + kPadY * 2,
                   radar::kColorBackground);
  s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
  s_draw->drawString(text, x, y);
}

/** The grid colour, dimmed while the idle clock is showing. */
uint16_t gridColor(uint16_t c) {
  if (!s_idle_fade) return c;
  // RGB565 channels at about 70%.
  const uint16_t r = ((c >> 11) & 0x1F) * 70 / 100;
  const uint16_t g = ((c >> 5) & 0x3F) * 70 / 100;
  const uint16_t b = (c & 0x1F) * 70 / 100;
  return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

void drawGridRing(int cx, int cy, int r, uint16_t color) {
  if (r <= 0) {
    return;
  }
  const int thickness = std::max(1, radar::px(1));  // same as the outer ring
  color = gridColor(color);
  for (int i = 0; i < thickness && r - i > 0; ++i) {
    s_draw->drawCircle(cx, cy, r - i, color);
  }
}

/** The outer ring: one thin line (about 1 px on the S, 2 px on the L). */
void drawOuterRing(int cx, int cy, int r) {
  const int thickness = std::max(1, radar::px(1));
  for (int i = 0; i < thickness && r - i > 0; ++i) {
    s_draw->drawCircle(cx, cy, r - i, gridColor(config::kUiRing));
  }
}

void drawRings(int cx, int cy, int outer_radius) {
  for (int i = 1; i <= radar::kRingCount; ++i) {
    const int r = (outer_radius * i) / radar::kRingCount;
    if (i == radar::kRingCount) {
      drawOuterRing(cx, cy, r);
    } else {
      drawGridRing(cx, cy, r, radar::kColorGrid);
    }
  }
}

void drawCrosshairs(int cx, int cy, int radius, uint16_t color) {
  // Endpoints turned by the rotation adjustment (no-op when it's 0).
  int x0 = cx, y0 = cy - radius, x1 = cx, y1 = cy + radius;
  radar::rotateScreenPoint(cx, cy, &x0, &y0);
  radar::rotateScreenPoint(cx, cy, &x1, &y1);
  color = gridColor(color);
  const float half = std::max(0.5f, radar::px(1) / 2.0f);  // same weight as the rings
  s_draw->drawWideLine(x0, y0, x1, y1, half, color);
  x0 = cx - radius; y0 = cy; x1 = cx + radius; y1 = cy;
  radar::rotateScreenPoint(cx, cy, &x0, &y0);
  radar::rotateScreenPoint(cx, cy, &x1, &y1);
  s_draw->drawWideLine(x0, y0, x1, y1, half, color);
}

void drawCenterDot(int cx, int cy) {
  if (s_idle_fade) return;  // it would sit on the clock's colon
  s_draw->fillSmoothCircle(cx, cy, radar::kCenterDotRadius, radar::kColorCenter);
}

/** Optional distance numbers, no units: one in the middle of each ring band
 *  (6 | 13 | 19 | 25), on the east spoke. They replace the outer ring's own
 *  "25km" label. Drawn after the aircraft tags so a tag always wins: a number
 *  a tag sits on is left out. */
void drawRingLabels() {
  if (!radar::settings().ring_labels || s_idle_fade || s_globe_shown ||
      s_info_active) {
    return;
  }
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  applyScaleStyle();
  const int th = s_draw->fontHeight();
  constexpr int kPadX = radar::px(2);
  constexpr int kPadY = radar::px(1);
  char text[12];
  for (int i = 1; i <= radar::kRingCount; ++i) {
    radar::formatRingLabel(text, sizeof(text), i);
    const int tw = s_draw->textWidth(text);
    const int r_in = (radar::kGridOuterRadius * (i - 1)) / radar::kRingCount;
    const int r_out = (radar::kGridOuterRadius * i) / radar::kRingCount;
    int x = cx + (r_in + r_out) / 2;
    int y = cy;
    radar::rotateScreenPoint(cx, cy, &x, &y);
    if (placedOverlap({x - tw / 2 - 1, y - th / 2, x + tw / 2 + 1, y + th / 2}) > 0) {
      continue;
    }
    s_draw->fillRect(x - tw / 2 - kPadX, y - th / 2 - kPadY, tw + kPadX * 2,
                     th + kPadY * 2, radar::kColorBackground);
    s_draw->setTextDatum(textdatum_t::middle_center);
    s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
    s_draw->drawString(text, x, y);
  }
}

/** Draw the compass letters on top of everything else. In plane info mode the
 *  card draws the side letters and hides the half it sits on, so only the
 *  letter on the radar half is drawn here. */
// The place name at the bottom of the radar (an option on the settings page).
void drawPlaceName() {
  if (!radar::settings().show_place || s_info_active || s_idle_fade || s_globe_shown) return;
  const char* name = services::location::currentName();
  if (name == nullptr || name[0] == '\0') return;
  initTagLabelMetrics();
  applyTagStyle();
  using radar::px;
  const int w = s_draw->textWidth(name);
  const int h = s_draw->fontHeight();
  const int cx = radar::kCenterX;
  const int y = radar::kSize * 202 / 240;
  s_draw->fillRect(cx - w / 2 - px(4), y - h / 2 - px(1), w + px(8), h + px(2),
                   radar::kColorBackground);
  s_draw->setTextDatum(textdatum_t::middle_center);
  s_draw->setTextColor(config::kUiDim, radar::kColorBackground);
  s_draw->drawString(name, cx, y);
  s_draw->setTextDatum(textdatum_t::top_left);
}

void drawCardinalLabels() {
  if (s_globe_shown) return;  // the globe screen has no compass
  const int cx = radar::kCenterX;
  const int cy = radar::kCenterY;
  const int edge = radar::kSize - 1;

  // Top/right/bottom/left labels follow the chosen "top of screen" direction.
  static const char* const kDirs[] = {"N", "E", "S", "W"};
  const uint8_t f = radar::facing();
  if (!s_info_active || !s_info_card_top) {
    drawCardinalLabel(kDirs[f % 4], cx, radar::kCardinalNorthOffsetY,
                      textdatum_t::top_center);
  }
  if (!s_info_active || s_info_card_top) {
    drawCardinalLabel(kDirs[(f + 2) % 4], cx, edge + radar::kCardinalSouthOffsetY,
                      textdatum_t::bottom_center);
  }
  if (!s_info_active) {
    drawCardinalLabel(kDirs[(f + 3) % 4], 0, cy, textdatum_t::middle_left);
    drawCardinalLabel(kDirs[(f + 1) % 4], edge, cy, textdatum_t::middle_right);
  }
}

/** Just the left and right labels (redrawn over the plane info card's edge). */
void drawSideLabels() {
  static const char* const kDirs[] = {"N", "E", "S", "W"};
  const uint8_t f = radar::facing();
  drawCardinalLabel(kDirs[(f + 3) % 4], 0, radar::kCenterY, textdatum_t::middle_left);
  drawCardinalLabel(kDirs[(f + 1) % 4], radar::kSize - 1, radar::kCenterY,
                    textdatum_t::middle_right);
}

int scaleLabelAnchorX(int cx, int outer_radius) {
  return cx + outer_radius - radar::kScaleGapFromOuterRing;
}

void drawScaleLabel(int cx, int cy, int outer_radius) {
  if (s_idle_fade) return;  // the idle clock shows no range label
  // Ring numbers on: the outer one is drawn with the others (plane info keeps
  // the old label, as the numbers are hidden there).
  if (radar::settings().ring_labels && !s_info_active) return;
  char scale_label[12];
  if (s_info_active && s_info_pos > 0) {
    // Plane info: the range isn't needed here, so this spot says which plane
    // this is ("2/5"): how many taps are left before the radar.
    snprintf(scale_label, sizeof(scale_label), "%d/%d", s_info_pos, s_info_total);
  } else {
    radar::formatCurrentRing3Label(scale_label, sizeof(scale_label));
  }
  int x = scaleLabelAnchorX(cx, outer_radius);
  int y = cy;
  radar::rotateScreenPoint(cx, cy, &x, &y);
  drawScaleLabelWithBackground(scale_label, x, y);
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
  // Under the rings, crosshairs and planes so the wedge never hides them.
  if (radar::settings().sweep) {
    drawSweep();
  }
  drawRings(cx, cy, grid_r);
  drawCrosshairs(cx, cy, grid_r, radar::kColorGrid);
  initPalette();
  runway::drawLargeAirportRunways(gfx);
  drawCenterDot(cx, cy);
  drawScaleLabel(cx, cy, grid_r);
  gfx.setTextDatum(textdatum_t::top_left);
}

bool ensureFrameSprite() {
  if (s_frame_ready) {
    return true;
  }
  if (!s_frame.create(radar::kSize, radar::kSize, kStripRows)) {
    Serial.println("radar: frame sprite alloc failed");
    return false;
  }
  s_frame_ready = true;
  return true;
}

// Double-buffered frame: each strip is composed off-screen (grid, aircraft,
// labels) and then sent to the panel, so nothing is ever erased on screen and
// there's no flicker.
void renderFrame() {
  // Screen position setting: the frame is sent moved by this much. When it
  // changes, clear the screen once so no old edge is left behind.
  const int dx = radar::settings().shift_x;
  const int dy = radar::settings().shift_y;
  static int last_dx = 0;
  static int last_dy = 0;
  if (dx != last_dx || dy != last_dy) {
    tft.fillScreen(TFT_BLACK);
    last_dx = dx;
    last_dy = dy;
  }
  s_frame_ms = millis();
  sampleEdgeFlash();  // one blink phase for every strip of this frame
  for (int top = 0; top < radar::kSize; top += s_frame.rows()) {
    s_frame.setTop(top);
    s_first_pass = top == 0;
    drawStaticGrid(s_frame);  // opens its own DrawScope(s_frame)
    {
      const DrawScope scope(s_frame);
      drawAircraft();
      drawEdgeFlash();
      // N/E/S/W on top of the edge dots, left out where a tag sits on one.
      drawRingLabels();
      drawCardinalLabels();
      drawPlaceName();
      drawMessage();
      if (s_hold_hint != 0) drawHoldHint();
      else drawRangeToast();
      drawNoData();
      drawGlobeNote();
    }
    s_frame.pushStrip(dx, dy);
  }
  s_first_pass = true;
  tft.setTextDatum(textdatum_t::top_left);
}

}  // namespace

void radarDisplayPrepare() {
  // Reserve the frame strip, the big-text sprite and the canvas font now,
  // before WiFi and secure connections carve up memory: allocated first, they
  // sit at one end and leave the rest in larger pieces.
  initPalette();
  if (ensureFrameSprite()) displayFontEnsureLoaded(s_frame);
  if (!s_text_sprite_ready) {
    s_text_sprite.setColorDepth(1);
    if (s_text_sprite.createSprite(kTextSpriteW, kTextSpriteH) != nullptr) {
      s_text_sprite.createPalette();
      s_text_sprite_ready = true;
    }
  }
  Serial.printf("Display ready: heap %u KB, largest block %u KB\n",
                static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
                static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
}

void radarDisplayDraw() {
  initPalette();
  initLabelMetrics();

  if (ensureFrameSprite()) {
    renderFrame();
    return;
  }

  // Fallback when the sprite can't be allocated: draw straight to the panel.
  s_frame_ms = millis();
  sampleEdgeFlash();
  const DrawScope scope(tft);
  drawStaticGrid(tft);
  drawAircraft();
  drawEdgeFlash();
  drawRingLabels();
  drawCardinalLabels();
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

void radarInfoStart() {
  s_info_active = true;
  s_globe_wanted = false;
  s_qr_wanted = false;
  s_qr_have = false;
  s_info_step = false;
  s_info_hex[0] = '\0';  // starts at the nearest plane
}

void radarInfoNext() { s_info_step = true; }

bool radarEdgeAlertPulsing() {
  return s_edge_flash_until_ms != 0 && radar::settings().alert_pulse;
}

void radarInfoStop() {
  s_info_active = false;
  s_globe_wanted = false;
  s_qr_wanted = false;
  s_qr_have = false;
}

void radarInfoSetGlobe(bool on) {
  s_globe_wanted = on;
  if (!on) s_globe_note = 0;
}

bool radarInfoGlobe() { return s_globe_wanted; }

void radarInfoSetQr(bool on) {
  s_qr_wanted = on;
  if (!on) s_qr_have = false;
}

bool radarInfoQr() { return s_qr_wanted; }

bool radarInfoActive() { return s_info_active; }

void radarSetHoldHint(int hint) { s_hold_hint = hint; }

void radarShowRangeToast() {
  snprintf(s_range_toast_l1, sizeof(s_range_toast_l1), "Range");
  s_range_toast_warn = false;
  radar::formatCurrentRing3Label(s_range_toast, sizeof(s_range_toast));
  // Stays up until the planes for the new range have loaded (a few seconds),
  // so an empty screen isn't mistaken for "no planes"; 10 s at the most.
  s_range_toast_since_ms = millis();
  s_range_toast_wait_data = true;
  s_range_toast_until_ms = millis() + 10000;
}

// The L's GC9B72 panel doesn't reliably come back from the panel's own sleep
// command, so on the L the screen is darkened with the backlight alone (the
// panel stays awake, showing black). The S has no backlight control, so it
// uses the panel's sleep command as before.
void radarDisplaySleep() {
  tft.fillScreen(TFT_BLACK);
  if (config::kHasBacklight) {
    tft.setBrightness(0);
    return;
  }
  tft.sleep();
}

void radarDisplayWake() {
  if (config::kHasBacklight) {
    tft.setBrightness(static_cast<uint8_t>(
        (radar::settings().brightness * 255U + 50U) / 100U));
    return;
  }
  tft.wakeup();
}

}  // namespace ui
