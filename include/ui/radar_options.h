#pragma once

#include <cstddef>
#include <cstdint>

namespace ui::radar {

/**
 * Radar settings stored in NVS and edited on the /radar settings page.
 * Location, range, units and runways live in their own modules
 * (radar_location, radar_range); everything else lives here.
 */
/** label_count value meaning "symbols only". */
constexpr uint8_t kNoLabels = 255;
/** Largest screen position adjustment, in pixels. */
constexpr int kMaxShift = 20;
/** Largest rotation adjustment, in degrees. */
constexpr int kMaxRotate = 15;

/** cos/sin of the rotation adjustment, updated whenever settings change. */
extern float g_rot_cos;
extern float g_rot_sin;

/** Turn a screen offset (right, up) clockwise by the rotation adjustment. */
inline void applyRotation(float* right, float* up) {
  if (g_rot_sin == 0.0f) return;
  const float r = *right;
  const float u = *up;
  *right = r * g_rot_cos + u * g_rot_sin;
  *up = u * g_rot_cos - r * g_rot_sin;
}

/** Turn a screen point (x, y) about the centre (cx, cy) the same way. */
inline void rotateScreenPoint(int cx, int cy, int* x, int* y) {
  if (g_rot_sin == 0.0f) return;
  float r = static_cast<float>(*x - cx);
  float u = static_cast<float>(cy - *y);
  applyRotation(&r, &u);
  *x = cx + static_cast<int>(r + (r >= 0 ? 0.5f : -0.5f));
  *y = cy - static_cast<int>(u + (u >= 0 ? 0.5f : -0.5f));
}

struct Settings {
  // --- Display ---
  /** Hide aircraft above this altitude (feet). 0 = no limit. */
  int32_t max_alt_ft = 0;
  /** Compass direction at the top of the screen: 0 N, 1 E, 2 S, 3 W. */
  uint8_t facing = 0;
  /** Colour aircraft by altitude band instead of plain red. */
  bool alt_colours = true;
  /** Short trail of recent positions behind each aircraft. */
  bool trails = false;
  /** Different symbols for helicopters, light aircraft and heavies. */
  bool symbols = true;
  /** Aircraft drawn as 0 = arrows, 1 = plane shapes (by type). */
  uint8_t plane_style = 1;
  /** Brackets around the nearest (or tapped-to) aircraft, with its speed. */
  bool focus = true;
  /** Show a clock when nothing is inside the rings. */
  bool idle_clock = true;
  /** "Planes today" count under the idle clock. */
  bool idle_stats = true;
  /** Up/down arrow by the altitude of climbing/descending aircraft. */
  bool climb_arrows = false;
  /** Rotating radar sweep line (looks only). */
  bool sweep = false;
  /** Line in front of each aircraft showing its heading and speed. */
  bool track_lines = true;
  /** Distance written beside every ring, not just the outer one. */
  bool ring_labels = false;
  /** A dot on the outer ring for each aircraft that is beyond the range. */
  bool edge_dots = true;
  /** The name of the place (a saved place or busy airspace) at the bottom of the radar. */
  bool show_place = true;
  /** Colour scheme: index into config::kSchemes (0 = classic green). */
  uint8_t scheme = 0;
  /** Label only this many of the nearest aircraft. 0 = label all,
   *  kNoLabels = none (emergencies still get one). */
  uint8_t label_count = 4;
  /** Also draw runways of medium airports (needs the runway overlay on). */
  bool medium_airports = false;
  /** Cycle the label: seconds each plane keeps the only label while it moves
   *  from plane to plane, nearest first and round again. 0 = off. */
  uint8_t auto_info = 0;
  /** Callsign and route only; the highlighted plane still gets the full label. */
  bool short_labels = true;
  /** Size of the text on the radar (labels, compass, runways), in percent. */
  uint8_t text_scale = 100;
  /** Move the picture to sit centrally in the bezel: pixels right / down
   *  (negative = left / up). */
  int8_t shift_x = 0;
  int8_t shift_y = 0;
  /** Turn the radar map this many degrees clockwise (negative = anticlockwise)
   *  for a screen that sits slightly twisted in its case. */
  int8_t rotate_deg = 0;

  // --- Military and alerts ---
  bool mil = true;
  bool mil_flash = false;
  /** Edge alert arc (military / watch / emergency): false = on-off flash,
   *  true = slow gentle pulse. */
  bool alert_pulse = true;
  /** Highlight squawk 7500/7600/7700 and declared emergencies. */
  bool emergency = true;
  /** Pulse the centre when an aircraft is within this many km. 0 = off. */
  uint8_t overhead_km = 0;
  /** Alert for aircraft matching the watchlist. */
  bool watch = true;
  /** Comma-separated: types (A388), callsign prefixes (RRR), regs, hex codes. */
  char watchlist[96] = "";

  // --- Routes ---
  bool routes = true;

  // --- Night mode (screen off on a schedule) ---
  bool night = false;
  /** Night follows sunset and sunrise at the radar's location (instead of
   *  night_start / night_end). */
  bool night_sun = false;
  uint8_t night_start = 23;
  uint8_t night_end = 7;
  /** POSIX TZ string used for the clock and night mode. */
  char tz[48] = "GMT0BST,M3.5.0/1,M10.5.0";

  // --- Messages, updates, data ---
  /** Show messages sent to the /radar/message web endpoint. */
  bool messages = false;
  /** Allow firmware updates from the browser (/update). */
  bool ota = false;
  /** Switch to adsb.lol if adsb.fi stops answering. */
  bool backup_sources = true;
  /** Quiet restart once a night to start fresh. */
  bool nightly_restart = true;
  /** Local hour (0-23) for the nightly restart. */
  uint8_t restart_hour = 4;
  /** GitHub updates: 0 off, 1 tell me (install with a click), 2 automatic. */
  uint8_t updates = 2;

  // --- Backlight (L only; the S's backlight isn't dimmable) ---
  /** Screen brightness in percent. */
  uint8_t brightness = 80;
  /** At night: 0 = screen off, otherwise dim to this percent. */
  uint8_t night_dim = 0;

  // --- Units (distance km/miles is in radar_range: useMiles()) ---
  /** Altitude: 0 feet, 1 metres. */
  uint8_t alt_unit = 0;
  /** Speed: 0 knots, 1 mph, 2 km/h. */
  uint8_t speed_unit = 0;
};

/** Load saved settings from flash. Call once after boot. */
void optionsInit();

/** Current settings (read-only). Small fields are safe to read from any task. */
const Settings& settings();

/** A pixel height scaled by the text size setting. */
int scaledTextPx(int px);

/** Copy of all settings taken under a lock (use for strings in other tasks). */
Settings settingsCopy();

/** Validate, store and apply new settings. */
void saveSettings(const Settings& s);

/** Bumped on every save so other tasks can notice changes. */
uint32_t settingsGeneration();

/** Restore defaults (with the WiFi credential wipe). */
void optionsReset();

/** True if the aircraft matches an entry in the watchlist. */
bool watchlistMatches(const char* type, const char* callsign, const char* reg,
                      const char* hex);

// Convenience accessors used across the UI.
inline int32_t maxAltitudeFt() { return settings().max_alt_ft; }
inline uint8_t facing() { return settings().facing; }
inline bool highlightMilitary() { return settings().mil; }
inline bool flashOnMilitary() { return settings().mil_flash; }
inline bool showRoutes() { return settings().routes; }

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
  applyRotation(right, up);
}

/** True heading/track converted to an on-screen angle (0 = screen up). */
inline float screenHeadingDeg(float true_deg) {
  float d = true_deg - 90.0f * static_cast<float>(facing()) +
            static_cast<float>(settings().rotate_deg);
  while (d < 0.0f) d += 360.0f;
  while (d >= 360.0f) d -= 360.0f;
  return d;
}

/** Altitude for display: "GND", "12000 ft" / "3658 m", or "" if unknown. */
void formatAltitude(bool on_ground, bool known, int32_t alt_ft, char* out,
                    size_t len);
/** Speed from knots: "420 kt", "483 mph" or "778 km/h". */
void formatSpeed(float knots, char* out, size_t len);
/** Distance from km in the chosen unit: "8.2 km" / "5.1 mi" (one decimal
 *  under 10). */
void formatDistance(float km, char* out, size_t len);

}  // namespace ui::radar
