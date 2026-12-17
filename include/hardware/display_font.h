#pragma once

#include <LovyanGFX.hpp>

#include "config.h"

/** How much larger the embedded smooth font is drawn on this model than on
 *  the S (the L carries a 1.5x font, so it needs no extra scaling). */
constexpr float kVlwFontScale = config::kBoardL ? 1.5f : 1.0f;

bool displayFontInit();
bool displayFontIsSmooth();

/** Load embedded VLW font on gfx if smooth fonts are enabled and not already active. */
bool displayFontEnsureLoaded(lgfx::LGFXBase& gfx);

/** VLW: setTextSize scale (1.0 = font point size). Bitmap: no-op — use displayFontSetBitmap. */
void displayFontSetSmoothSize(lgfx::LGFXBase& gfx, float size);

/** Bitmap GFXfont fallback; clears any runtime VLW font on this instance. */
void displayFontSetBitmap(lgfx::LGFXBase& gfx, const lgfx::GFXfont* font);

/** Load the big clock-digit font (digits, colon, space) on gfx. It replaces the
 *  UI font there, so call displayFontRestoreUi() when done with it. */
bool displayFontLoadClock(lgfx::LGFXBase& gfx);
/** Put the normal UI font back on gfx after displayFontLoadClock(). */
bool displayFontRestoreUi(lgfx::LGFXBase& gfx);
