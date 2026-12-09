#pragma once

namespace ui {

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();

/**
 * Move the highlight brackets to the next-nearest aircraft (double tap).
 * Falls back to the nearest one after 30 s.
 */
void radarDisplayCycleFocus();

/** Full-screen card for the highlighted aircraft. False if none in range. */
bool radarDisplayShowDetail();
bool radarDisplayDetailActive();
void radarDisplayCloseDetail();

/** Blank the panel (night mode) / bring it back. */
void radarDisplaySleep();
void radarDisplayWake();

}  // namespace ui
