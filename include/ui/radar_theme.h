#pragma once

#include <cstdint>

#include "config.h"

namespace ui::radar {

// Sizes below are written for the 240x240 screen; px()/pxf() scale them for
// this build's screen (x1.5 on the XL).
constexpr int px(int v) { return config::uiPx(v); }
constexpr float pxf(float v) { return config::uiPxF(v); }

constexpr int kSize = config::kDisplayWidth;
constexpr int kCenterX = kSize / 2;
constexpr int kCenterY = kSize / 2;

/** Outermost grid ring (inside edge labels). */
constexpr int kGridOuterRadius = px(107);

/** N: offset from top edge (top_center, negative = up). */
constexpr int kCardinalNorthOffsetY = px(-1);
/** S: offset from bottom edge (bottom_center, positive = down). */
constexpr int kCardinalSouthOffsetY = px(3);

/** Gap between scale label right edge and outer ring on the east spoke (px). */
constexpr int kScaleGapFromOuterRing = px(6);

/** Target cap height (px) for N/S/E/W. */
constexpr int kCardinalLabelHeightPx = px(14);
/** Scale label is this many px shorter than cardinals. */
constexpr int kScaleBelowCardinalPx = px(3);

constexpr int kRingCount = 4;

/** Shared grid stroke: drawWideLine half-width (~2 px total); rings use the same px count. */
constexpr float kGridStrokeHalfWidth = pxf(1.0f);

constexpr int kCenterDotRadius = px(2);

/** Filled aircraft symbol (nose triangle). */
constexpr int kAircraftNoseLenPx = px(8);
constexpr int kAircraftTailLenPx = px(3);
constexpr int kAircraftTailHalfPx = px(4);
/** Track vector: ground distance covered in this many seconds at current gs. */
constexpr float kAircraftTrackHorizonSec = 60.0f;
/** Minimum visible vector when gs > 0 (px). */
constexpr int kAircraftSpeedLineMinPx = px(2);
/** Track line length uses this outer_km, not the active range preset. */
constexpr float kAircraftTrackRefOuterKm = 13.3f;
/** Shorter than full 60 s horizon at ref scale; ×1.5 length boost applied. */
constexpr float kAircraftTrackLengthScale = 1.5f / 5.0f;
/** drawWideLine half-width for speed vectors (~2 px total). */
constexpr float kAircraftTrackLineHalfWidth = pxf(1.0f);

constexpr float kRunwayLineWidthPx = pxf(2.0f);
constexpr float kRunwayLineHalfWidth = kRunwayLineWidthPx * 0.5f;
constexpr int kRunwayLabelHeightPx = kCardinalLabelHeightPx;
constexpr int kRunwayLabelGapPx = px(3);
/** Gap from triangle edge to tag block (px). */
constexpr int kAircraftLabelGapPx = px(1);
/** Keep symbol centroid inside outer ring by at least this inset (px). */
constexpr int kAircraftInsideRingInsetPx =
    kAircraftNoseLenPx + kAircraftTailHalfPx + 1;

/** Beyond-ring traffic: bearing cues on screen rim (correct direction, fixed radius). */
constexpr int kBeyondRingDotRadiusPx = px(4);
constexpr int kBeyondRingScreenMarginPx = px(2);
/** Target cap height (px) for aircraft tags (bold, slightly above scale label). */
constexpr int kAircraftTagLabelHeightPx = px(13);

/** RGB565 palette targets (applied in initPalette). */
constexpr uint8_t kBgR = 4;
constexpr uint8_t kBgG = 10;
constexpr uint8_t kBgB = 28;
constexpr uint8_t kGridR = 16;
constexpr uint8_t kGridG = 100;
constexpr uint8_t kGridB = 32;
constexpr uint8_t kAircraftR = 255;
constexpr uint8_t kAircraftG = 0;
constexpr uint8_t kAircraftB = 0;
constexpr uint8_t kTrackR = 255;
constexpr uint8_t kTrackG = 0;
constexpr uint8_t kTrackB = 255;
constexpr uint8_t kTagTypeR = 255;
constexpr uint8_t kTagTypeG = 200;
constexpr uint8_t kTagTypeB = 0;
constexpr uint8_t kTagAltR = 90;
constexpr uint8_t kTagAltG = 200;
constexpr uint8_t kTagAltB = 255;
constexpr uint8_t kRunwayR = 56;
constexpr uint8_t kRunwayG = 150;
constexpr uint8_t kRunwayB = 170;
/** Military aircraft: white symbol + ring, white callsign. */
constexpr uint8_t kMilitaryR = 255;
constexpr uint8_t kMilitaryG = 255;
constexpr uint8_t kMilitaryB = 255;
constexpr int kMilitaryRingRadiusPx = kAircraftNoseLenPx + px(3);
/** Route line (origin>destination) in the aircraft tag. */
constexpr uint8_t kRouteR = 130;
constexpr uint8_t kRouteG = 255;
constexpr uint8_t kRouteB = 130;
/** Lighter teal for ICAO labels (vs runway lines). */
constexpr uint8_t kRunwayLabelR = 110;
constexpr uint8_t kRunwayLabelG = 210;
constexpr uint8_t kRunwayLabelB = 230;

extern uint16_t kColorBackground;
extern uint16_t kColorGrid;
extern uint16_t kColorLabel;
extern uint16_t kColorCenter;
extern uint16_t kColorAircraft;
extern uint16_t kColorTrackVector;
extern uint16_t kColorTagType;
extern uint16_t kColorTagAltitude;
extern uint16_t kColorRunway;
extern uint16_t kColorRunwayLabel;
extern uint16_t kColorMilitary;
extern uint16_t kColorRoute;
extern uint16_t kColorTrail;
extern uint16_t kColorFocus;
extern uint16_t kColorEmergency;
extern uint16_t kColorClock;
extern uint16_t kColorWatch;
extern uint16_t kColorSweep;

/** Altitude bands (ft, upper bounds) and their colours, low to high. */
constexpr int32_t kAltBandTopFt[] = {1000, 5000, 10000, 20000, 30000};
constexpr uint8_t kAltBandRgb[][3] = {
    {255, 110, 0},   // < 1,000 ft   orange
    {255, 190, 0},   // < 5,000 ft   amber
    {235, 245, 0},   // < 10,000 ft  yellow
    {60, 255, 80},   // < 20,000 ft  green
    {0, 210, 255},   // < 30,000 ft  cyan
    {200, 120, 255}, // 30,000 ft +  violet
};
constexpr int kAltBandCount = sizeof(kAltBandRgb) / sizeof(kAltBandRgb[0]);

/** Trails: dim line of recent positions. */
constexpr uint8_t kTrailR = 70;
constexpr uint8_t kTrailG = 95;
constexpr uint8_t kTrailB = 120;
/** Focus brackets (nearest / tapped aircraft). */
constexpr uint8_t kFocusR = 255;
constexpr uint8_t kFocusG = 240;
constexpr uint8_t kFocusB = 0;
constexpr int kFocusBoxHalfPx = px(13);
constexpr int kFocusCornerPx = px(5);
/** Idle clock colour. */
constexpr uint8_t kClockR = 60;
constexpr uint8_t kClockG = 220;
constexpr uint8_t kClockB = 110;
/** Symbol scale by ADS-B category. */
constexpr float kLightAircraftScale = 0.7f;
constexpr float kHeavyAircraftScale = 1.3f;
constexpr int kRotorRadiusPx = px(3);
constexpr int kRotorBladePx = px(8);

}  // namespace ui::radar
