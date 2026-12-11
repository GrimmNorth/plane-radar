#include "hardware/display.h"

#include "hardware/display_font.h"

LGFX tft;

void displayInit() {
  tft.init();
  tft.setRotation(0);
  tft.fillScreen(TFT_BLACK);  // clear whatever the panel's memory held
  // The L's backlight stays off until main decides (a quiet boot keeps it
  // dark); the S's backlight isn't controllable.
  tft.setBrightness(config::kHasBacklight ? 0 : 255);
  tft.setTextWrap(false);
  displayFontInit();
}
