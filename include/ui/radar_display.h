#pragma once

namespace ui {

/** Reserve the frame buffer and fonts early in setup(), before WiFi, so they
 *  don't split the memory secure connections need later. */
void radarDisplayPrepare();

/** Draw the static sonar/radar grid (black disc, green overlay, labels). */
void radarDisplayDraw();

/** Redraw aircraft only (blits cached grid; no full-screen clear). */
void radarDisplayRefreshAircraft();



/** Blank the panel (night mode) / bring it back. */
void radarDisplaySleep();
void radarDisplayWake();

}  // namespace ui
