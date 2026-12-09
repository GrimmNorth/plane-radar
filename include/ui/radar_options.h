#pragma once

#include <cstddef>
#include <cstdint>

namespace ui::radar {

/**
 * Radar settings stored in NVS and edited on the /radar settings page.
 * Location, range, units and runways live in their own modules
 * (radar_location, radar_range); everything else lives here.
 */
struct Settings {
  // --- Display ---
  /** Hide aircraft above this altitude (feet). 0 = no limit. */
  int32_t max_alt_ft = 0;
  /** Compass direction at the top of the screen: 0 N, 1 E, 2 S, 3 W. */
  uint8_t facing = 0;
  /** Colour aircraft by altitude band instead of plain red. */
  bool alt_colours = false;
  /** Short trail of recent positions behind each aircraft. */
  bool trails = false;
  /** Different symbols for helicopters, light aircraft and heavies. */
  bool symbols = true;
  /** Brackets around the nearest (or tapped-to) aircraft, with its speed. */
  bool focus = true;
  /** Show a clock when nothing is inside the rings. */
  bool idle_clock = true;
  /** Weather (Open-Meteo) under the idle clock. */
  bool weather = true;
  /** "Planes today" count under the idle clock. */
  bool idle_stats = true;
  /** Up/down arrow by the altitude of climbing/descending aircraft. */
  bool climb_arrows = false;
  /** Rotating radar sweep line (looks only). */
  bool sweep = false;
  /** Hold the button ~1 s for a full-screen card about the highlighted plane. */
  bool detail_card = true;
  /** Label only this many of the nearest aircraft. 0 = label all. */
  uint8_t label_count = 4;
  /** Callsign and route only; the highlighted plane still gets the full label. */
  bool short_labels = true;

  // --- Military and alerts ---
  bool mil = true;
  bool mil_flash = false;
  /** Highlight squawk 7500/7600/7700 and declared emergencies. */
  bool emergency = true;
  /** Pulse the centre when an aircraft is within this many km. 0 = off. */
  uint8_t overhead_km = 0;
  /** Alert for aircraft matching the watchlist. */
  bool watch = true;
  /** Comma-separated: types (A388), callsign prefixes (RRR), regs, hex codes. */
  char watchlist[96] = "A388,B748,RRR,H47,EC35";

  // --- Routes ---
  bool routes = true;

  // --- Night mode (screen off on a schedule) ---
  bool night = false;
  uint8_t night_start = 23;
  uint8_t night_end = 7;
  /** POSIX TZ string used for the clock and night mode. */
  char tz[48] = "GMT0BST,M3.5.0/1,M10.5.0";

  // --- Home Assistant (MQTT) ---
  bool mqtt = false;
  char mqtt_host[64] = "";
  uint16_t mqtt_port = 1883;
  char mqtt_user[33] = "";
  char mqtt_pass[65] = "";
  /** Let Home Assistant change range, screen and night mode. */
  bool mqtt_control = true;

  // --- Messages, updates, data ---
  /** Show messages sent from Home Assistant or the web endpoint. */
  bool messages = true;
  /** Allow firmware updates from the browser (/update). */
  bool ota = true;
  /** Switch to adsb.lol if adsb.fi stops answering. */
  bool backup_sources = true;
  /** Quiet restart once a night to start fresh. */
  bool nightly_restart = true;
  /** Local hour (0-23) for the nightly restart. */
  uint8_t restart_hour = 4;
};

/** Load saved settings from flash. Call once after boot. */
void optionsInit();

/** Current settings (read-only). Small fields are safe to read from any task. */
const Settings& settings();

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
}

/** True heading/track converted to an on-screen angle (0 = screen up). */
inline float screenHeadingDeg(float true_deg) {
  float d = true_deg - 90.0f * static_cast<float>(facing());
  while (d < 0.0f) d += 360.0f;
  while (d >= 360.0f) d -= 360.0f;
  return d;
}

}  // namespace ui::radar
