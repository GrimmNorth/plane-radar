#pragma once

#include <cstdint>

namespace ui::radar {

/**
 * Extra display options set from the setup portal and stored in NVS:
 * altitude ceiling, screen orientation, military highlighting and routes.
 */

/** Load saved options from flash. Call once after boot. */
void optionsInit();

/** Hide aircraft above this altitude (feet). 0 = no limit. */
int32_t maxAltitudeFt();

/**
 * Which compass direction is at the top of the screen:
 * 0 = North, 1 = East, 2 = South, 3 = West.
 */
uint8_t facing();

/** Draw military aircraft in their own colour with a ring. */
bool highlightMilitary();
/** Flash the screen edge when a new military aircraft appears. */
bool flashOnMilitary();
/** Look up and show origin > destination for airline flights. */
bool showRoutes();

/** Portal save handlers (raw form values). */
void saveMaxAltitudeFromPortal(const char* value);
void saveFacingFromPortal(const char* value);
void saveMilitaryFromPortal(const char* highlight_checkbox,
                            const char* flash_checkbox);
void saveRoutesFromPortal(const char* checkbox_value);

/** Restore defaults (with the WiFi credential wipe). */
void optionsReset();

/**
 * Rotate a true east/north offset into screen right/up for the current
 * facing. Works for km or px.
 */
inline void rotateForFacing(float east, float north, float* right, float* up) {
  switch (facing()) {
    case 1:  // East at top: north appears on the left
      *right = -north;
      *up = east;
      break;
    case 2:  // South at top
      *right = -east;
      *up = -north;
      break;
    case 3:  // West at top: north appears on the right
      *right = north;
      *up = -east;
      break;
    default:
      *right = east;
      *up = north;
      break;
  }
}

/** True heading/track converted to an on-screen angle (0 = screen up). */
inline float screenHeadingDeg(float true_deg) {
  float d = true_deg - 90.0f * static_cast<float>(facing());
  while (d < 0.0f) d += 360.0f;
  while (d >= 360.0f) d -= 360.0f;
  return d;
}

}  // namespace ui::radar
