#pragma once

namespace ui {

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();



/** Blank the panel (night mode) / bring it back. */
void radarDisplaySleep();
void radarDisplayWake();

}  // namespace ui
