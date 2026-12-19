#pragma once

#include <cstdint>

#include <driver/gpio.h>

namespace config {

// --- Which radar this build is for ---
// Two models: S (small, env esp32dev_s) with the 1.28" 240x240 GC9A01, and
// L (large, env esp32dev_l, defines BOARD_L) with the 2.1" 360x360 GC9B72
// and a dimmable backlight.
#if defined(BOARD_L)
constexpr bool kBoardL = true;
#else
constexpr bool kBoardL = false;
#endif

// --- Wi-Fi portal ---
// Each model gets its own names so both radars can share a network.
constexpr const char* kPortalApName = kBoardL ? "PlaneRadar-L-Setup" : "PlaneRadar-S-Setup";
constexpr char kPortalIp[] = "192.168.4.1";
/** mDNS host (no ".local" suffix); browser: http://plane-radar.local */
/** Shown in the boot log, the settings page status and the portal title. */
constexpr char kFirmwareVersion[] = "4.5.17";
/** Where signed updates are published (this repository's GitHub Pages site,
 *  by .github/workflows/publish.yml). Must end with a slash. */
constexpr char kUpdateBaseUrl[] = "https://grimmnorth.github.io/plane-radar/";

constexpr const char* kPortalHostname = kBoardL ? "plane-radar-l" : "plane-radar-s";
constexpr const char* kPortalHostUrl = kBoardL ? "plane-radar-l.local" : "plane-radar-s.local";
/** Update manifest and signature for this model on the update site. */
constexpr const char* kUpdateManifest = kBoardL ? "manifest-l.json" : "manifest.json";
constexpr const char* kUpdateSignature = kBoardL ? "manifest-l.sig" : "manifest.sig";
// "What's new" text for the published version (both models), checked against
// the notes_sha256 in the signed manifest.
constexpr const char* kUpdateNotes = "notes.txt";

/** Per-attempt STA connect wait (ms); retried kWifiConnectAttempts times. */
constexpr unsigned long kWifiConnectAttemptMs = 15000;
constexpr uint8_t kWifiConnectAttempts = 3;
constexpr unsigned long kWifiPortalTimeoutSec = 0;  // 0 = no timeout while configuring
constexpr unsigned long kWifiConnectingFrameMs = 50;
/** Wait after disconnect before reconnecting (avoids portal on brief drops). */
constexpr unsigned long kWifiDownGraceMs = 4000;
/** Minimum interval between background reconnect tries. */
constexpr unsigned long kWifiReconnectIntervalMs = 15000;

// --- BOOT button (active LOW) ---
constexpr gpio_num_t kBootPin = GPIO_NUM_0;   // the DevKit's BOOT button
// Optional external button: any momentary switch between this pin and GND
// (no resistor needed) works exactly like BOOT. D13 sits next to a GND pin on
// the EN/VIN header (2nd and 3rd pin up from the USB end). Leave the switch off and it does nothing.
constexpr gpio_num_t kExtButtonPin = GPIO_NUM_13;
// Held this long: wipe WiFi and settings. Long, so a slow plane info press
// can't get there by accident; a countdown shows from kBootInfoMaxMs.
constexpr unsigned long kBootResetHoldMs = 20000UL;
// The "Reset in N..." countdown only appears for the last part of the hold.
constexpr unsigned long kBootResetCountdownMs = 10000UL;
// Held between these and let go: change the range (in plane info the hold
// shows the globe instead). Letting go after kBootInfoMaxMs (but before the
// reset) does nothing.
constexpr unsigned long kBootInfoHoldMs = 800UL;
constexpr unsigned long kBootInfoMaxMs = 3000UL;
// Held between kBootInfoMaxMs and this, then let go: show the IP address again.
// (Past this the reset countdown starts.)
constexpr unsigned long kBootAddrMaxMs = kBootResetHoldMs - kBootResetCountdownMs;
/** Ignore BOOT taps shorter than this (debounce). */
constexpr unsigned long kBootTapMinMs = 40UL;

// --- Display (SPI, VSPI pins) ---
// Both radars use GPIO 18 (SCL) and 23 (SDA); the L's screen board orders
// CS, DC and RST differently, and adds a backlight wire on GPIO 4.
#if defined(BOARD_L)
// 2.1" round GC9B72, 360x360
constexpr gpio_num_t kDisplayPinRst = GPIO_NUM_5;
constexpr gpio_num_t kDisplayPinCs = GPIO_NUM_16;
constexpr gpio_num_t kDisplayPinDc = GPIO_NUM_17;
constexpr int kDisplayPinBl = 4;  // backlight, active high (PWM dimmable)
constexpr int kDisplayWidth = 360;
constexpr int kDisplayHeight = 360;
constexpr bool kDisplayInvert = false;
constexpr bool kDisplayRgbOrder = true;
// The panel setting above already gives true colours.
constexpr bool kSwapRedBlue = false;
#else
// 1.28" round GC9A01, 240x240
constexpr gpio_num_t kDisplayPinRst = GPIO_NUM_17;
constexpr gpio_num_t kDisplayPinCs = GPIO_NUM_5;
constexpr gpio_num_t kDisplayPinDc = GPIO_NUM_16;
constexpr int kDisplayPinBl = -1;  // backlight wired straight to 3V3
constexpr int kDisplayWidth = 240;
constexpr int kDisplayHeight = 240;
// GC9A01 modules often need invert + BGR for correct black/green output
constexpr bool kDisplayInvert = true;
constexpr bool kDisplayRgbOrder = true;
// This panel still shows red and blue swapped, so the radar's coloured
// marks (aircraft, alerts, altitude bands) swap them back in software.
constexpr bool kSwapRedBlue = true;
#endif
constexpr gpio_num_t kDisplayPinMosi = GPIO_NUM_23;  // display SDA
constexpr gpio_num_t kDisplayPinSclk = GPIO_NUM_18;  // display SCL
constexpr bool kHasBacklight = kDisplayPinBl >= 0;

/** The layout was designed at 240x240; the L scales everything by 1.5. */
constexpr float kUiScale = kDisplayWidth / 240.0f;
/** A size in pixels from the 240x240 design, scaled for this screen. */
constexpr int uiPx(int px) { return static_cast<int>(px * kUiScale + 0.5f); }
constexpr float uiPxF(float px) { return px * kUiScale; }

// The L has longer jumper wires to a bigger panel: a little slower.
constexpr uint32_t kDisplaySpiWriteHz = kBoardL ? 26666666 : 40000000;

// --- Radar center defaults (overridden via WiFi setup portal) ---
constexpr double kDefaultRadarLat = 52.3676;
constexpr double kDefaultRadarLon = 4.9041;

/** Poll adsb.fi (API public limit: 1 req/s). */
constexpr unsigned long kAdsbFetchIntervalMs = 5000;
/** No successful fetch for this long (feed or network down): the radar shows
 *  an empty scope instead of planes dead-reckoned ever further from reality. */
constexpr unsigned long kAdsbStaleAfterMs = 60000;
/** Redraw cadence; aircraft are dead-reckoned along their track/speed so motion
 *  is smooth. ~4 Hz = 250 ms (panel scanout caps at ~24 Hz; the full-frame
 *  recompose+present is the practical limit ~10-15 Hz). */
constexpr unsigned long kRadarRedrawIntervalMs = 250;
/** Faster redraw while the sweep line is on, so it moves smoothly. */
constexpr unsigned long kRadarSweepRedrawIntervalMs = 100;
/** The globe screen is mostly still, so it redraws less often. */
constexpr unsigned long kGlobeRedrawIntervalMs = 500;
/** Legacy scale unused — fetch uses radar::fetchRadiusKm() to screen edge. */
constexpr float kAdsbFetchRadiusScale = 1.0f;
/** false = hide aircraft with alt_baro "ground"; true = show them too. */
constexpr bool kAdsbShowGroundAircraft = false;

// --- UI colors (RGB565) — status screens ---
constexpr uint16_t kColorBlack = 0x0000;
constexpr uint16_t kTextOnBlack = 0xFFFF;
// Palette shared with the settings page (navy, green accent, amber warning).
constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  // Same red/blue handling as the radar colours (S panel is wired BGR).
  return kSwapRedBlue
             ? static_cast<uint16_t>(((b & 0xF8) << 8) | ((g & 0xFC) << 3) | (r >> 3))
             : static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
// Colour schemes. The UI colours below are chosen at run time (Settings page,
// "Colour scheme"); the status screens and the radar both read them.
struct Rgb {
  uint8_t r, g, b;
};
struct UiScheme {
  const char* name;
  Rgb line;          // grid lines, edge ring on the status screens
  Rgb text;          // main text
  Rgb dim;           // supporting text
  Rgb accent;        // titles, sweep
  Rgb ring;          // outer ring, plane-view divider, route text
  Rgb warn;          // warnings
  Rgb tag_type;      // aircraft type in a label
  Rgb tag_alt;       // altitude in a label
  Rgb runway;        // runway outlines
  Rgb runway_label;  // runway names
  Rgb trail;         // flight trails
  bool red_bands;    // altitude colours in reds (night scheme)
};
inline constexpr UiScheme kSchemes[] = {
    {"Classic green", {17, 65, 38}, {230, 241, 248}, {138, 164, 184}, {50, 210, 106},
     {43, 163, 95}, {255, 176, 32}, {255, 176, 32}, {90, 200, 255}, {42, 106, 138},
     {110, 210, 230}, {70, 95, 120}, false},
    {"Amber", {74, 52, 16}, {255, 233, 194}, {185, 139, 74}, {255, 176, 32},
     {217, 138, 30}, {255, 122, 42}, {255, 176, 32}, {255, 233, 194}, {138, 90, 26},
     {230, 176, 96}, {122, 90, 40}, false},
    {"Ice blue", {20, 53, 79}, {230, 244, 255}, {143, 180, 208}, {90, 200, 255},
     {60, 157, 214}, {255, 176, 32}, {255, 176, 32}, {90, 200, 255}, {42, 106, 138},
     {110, 210, 230}, {70, 95, 120}, false},
    {"High contrast", {90, 90, 90}, {255, 255, 255}, {200, 200, 200}, {255, 230, 0},
     {255, 255, 255}, {255, 154, 0}, {255, 230, 0}, {255, 255, 255}, {138, 138, 138},
     {255, 255, 255}, {154, 154, 154}, false},
    {"Night red", {104, 24, 24}, {255, 179, 179}, {184, 96, 96}, {224, 64, 64},
     {168, 32, 32}, {255, 128, 64}, {255, 128, 128}, {255, 179, 179}, {122, 32, 32},
     {224, 128, 128}, {122, 48, 48}, true},
};
inline constexpr uint8_t kSchemeCount = sizeof(kSchemes) / sizeof(kSchemes[0]);

// Black: the navy of the settings page looks near-black on this panel anyway.
inline uint16_t kUiBg = rgb565(0, 0, 0);
inline uint16_t kUiLine = rgb565(22, 64, 90);
inline uint16_t kUiText = rgb565(230, 241, 248);
inline uint16_t kUiDim = rgb565(138, 164, 184);
inline uint16_t kUiAccent = rgb565(50, 210, 106);
// Mid green (in the default scheme) for the outer ring, the plane-view divider,
// globe ring and the route text.
inline uint16_t kUiRing = rgb565(43, 163, 95);
inline uint16_t kUiWarn = rgb565(255, 176, 32);
inline uint16_t kUiCyan = rgb565(90, 200, 255);
inline uint8_t gScheme = 0;

inline const UiScheme& scheme() { return kSchemes[gScheme]; }

/** Make scheme `i` the one in use (out of range = the first). */
inline void applyScheme(uint8_t i) {
  if (i >= kSchemeCount) i = 0;
  if (i == gScheme && kUiLine == rgb565(kSchemes[i].line.r, kSchemes[i].line.g,
                                        kSchemes[i].line.b)) {
    return;  // already applied (this runs every frame)
  }
  gScheme = i;
  const UiScheme& s = kSchemes[i];
  kUiLine = rgb565(s.line.r, s.line.g, s.line.b);
  kUiText = rgb565(s.text.r, s.text.g, s.text.b);
  kUiDim = rgb565(s.dim.r, s.dim.g, s.dim.b);
  kUiAccent = rgb565(s.accent.r, s.accent.g, s.accent.b);
  kUiRing = rgb565(s.ring.r, s.ring.g, s.ring.b);
  kUiWarn = rgb565(s.warn.r, s.warn.g, s.warn.b);
}

}  // namespace config
