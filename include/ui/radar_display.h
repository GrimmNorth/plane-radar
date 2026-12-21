#pragma once

namespace ui {

/** Reserve the frame buffer and fonts early in setup(), before WiFi, so they
 *  don't split the memory secure connections need later. */
void radarDisplayPrepare();

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();



/**
 * Plane info mode: one plane is highlighted and a card on the other half of
 * the screen shows its airline, route, altitude, speed, type and distance.
 * Start picks the nearest plane; Next steps one further out, and stepping
 * past the furthest ends the mode (radarInfoActive() turns false).
 */
void radarInfoStart();
void radarInfoNext();
void radarInfoStop();
bool radarInfoActive();
/** Plane info: show the globe of the highlighted plane's route instead of the
 *  radar (only once the route's airport positions are known). */
void radarInfoSetGlobe(bool on);
bool radarInfoGlobe();
/** Plane info: show a QR code for the highlighted plane (its page on adsb.lol)
 *  instead of the radar. The plane is remembered when it is switched on, so
 *  the code stays for that plane even if it flies out of range. */
void radarInfoSetQr(bool on);
bool radarInfoQr();

/** An edge alert is up in gentle-pulse style (wants a smoother redraw rate). */
bool radarEdgeAlertPulsing();

/** Overlay while the button is held: 0 none, -1 "let go: plane info",
 *  N > 0 "reset in N" countdown. */
void radarSetHoldHint(int hint);
/** Show the new range in the middle for a moment (after a range change). */
void radarShowRangeToast();

/** Blank the panel (night mode) / bring it back. */
void radarDisplaySleep();
void radarDisplayWake();

}  // namespace ui
