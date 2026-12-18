#include "ui/status_screens.h"

#include <lgfx/v1/lgfx_fonts.hpp>

#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstring>

#include "config.h"
#include "hardware/display.h"
#include "hardware/display_font.h"

namespace {

// Sizes are for the 240x240 screen; config::uiPx() scales them (x1.5 on the L).
constexpr int kLineGap = config::uiPx(6);
const int kCenterX = config::kDisplayWidth / 2;
const int kCenterY = config::kDisplayHeight / 2;

constexpr int kSpinnerDotCount = 10;
constexpr int kSpinnerRadius = config::uiPx(113);
constexpr int kSpinnerDotRadius = config::uiPx(2);
constexpr int kSpinnerEraseRadius = config::uiPx(4);
constexpr float kSpinnerStepDeg = 6.0f;

struct SpinnerDot {
  int x = 0;
  int y = 0;
  float deg = 0.0f;
  bool drawn = false;
};

char s_connecting_ssid[33];
char s_ssid_line[33];
constexpr int kConnectingTextMaxWidthPx = config::uiPx(220);
float s_spinner_angle_deg = -90.0f;
SpinnerDot s_spinner_dots[kSpinnerDotCount];
bool s_connecting_text_drawn = false;

constexpr auto& kGfxTitle = fonts::FreeSans18pt7b;
constexpr auto& kGfxBody = fonts::FreeSans12pt7b;
constexpr auto& kGfxDetail = fonts::Font2;
constexpr auto& kPortalGfxTitle = fonts::FreeSansBold18pt7b;
constexpr auto& kPortalGfxBody = fonts::FreeSansBold12pt7b;
constexpr auto& kPortalGfxEmphasis = fonts::FreeSansBold18pt7b;
constexpr auto& kConnectingGfxDetail = fonts::FreeSans9pt7b;

struct TextLine {
  const char* text;
  float vlw_size;
  const lgfx::GFXfont* gfx_font;
  uint16_t color;
};

// Thin ring near the screen edge, like the settings page's card outline.
void drawEdgeRing() {
  const int r = config::uiPx(116);
  tft.fillArc(kCenterX, kCenterY, r, r + 1, 0.0f, 360.0f, config::kUiLine);
}

// Font helpers that scale text for this build's screen.
/** Draw at exactly `size` times the font's own size (1.0 = crisp). */
void setSmoothExact(float size) {
  displayFontSetSmoothSize(tft, size * config::kUiScale / kVlwFontScale);
}

/** The smooth font only looks clean at its own size: scaled up or down it
 *  comes out blocky or ragged. So every requested size draws at the font's own
 *  size; lines tell the screens apart by colour. Use setSmoothExact() to shrink
 *  a line that would not fit. */
void setSmooth(float /*size*/) { setSmoothExact(1.0f); }
void setBitmap(const lgfx::GFXfont* font) {
  displayFontSetBitmap(tft, font);
  tft.setTextSize(config::kUiScale);
}

int lineHeightGfx(const lgfx::GFXfont* font) {
  setBitmap(font);
  return tft.fontHeight();
}

int lineHeightVlw(float size) {
  setSmooth(size);
  return tft.fontHeight();
}

void applyLineStyle(const TextLine& line) {
  if (displayFontIsSmooth()) {
    setSmooth(line.vlw_size);
  } else {
    setBitmap(line.gfx_font);
  }
}

void drawTextBlock(const TextLine* lines, size_t count, int dy = 0) {
  const uint16_t bg = config::kUiBg;
  tft.fillScreen(bg);
  drawEdgeRing();
  tft.setTextDatum(textdatum_t::middle_center);

  int total_h = 0;
  for (size_t i = 0; i < count; ++i) {
    if (displayFontIsSmooth()) {
      total_h += lineHeightVlw(lines[i].vlw_size);
    } else {
      total_h += lineHeightGfx(lines[i].gfx_font);
    }
    if (i + 1 < count) {
      total_h += kLineGap;
    }
  }

  int y = (config::kDisplayHeight - total_h) / 2 + dy;
  for (size_t i = 0; i < count; ++i) {
    applyLineStyle(lines[i]);
    tft.setTextColor(lines[i].color, bg);
    const int h =
        displayFontIsSmooth() ? lineHeightVlw(lines[i].vlw_size)
                              : lineHeightGfx(lines[i].gfx_font);
    if (displayFontIsSmooth()) {
      // Only a line too wide for the round screen is shrunk.
      float size = 1.0f;
      while (tft.textWidth(lines[i].text) > config::uiPx(200) && size > 0.7f) {
        size -= 0.05f;
        setSmoothExact(size);
      }
    }
    tft.drawString(lines[i].text, kCenterX, y + h / 2);
    y += h + kLineGap;
  }
}

constexpr float kConnectingDetailVlw = 0.92f;

void applyConnectingDetailStyle() {
  if (displayFontIsSmooth()) {
    setSmooth(kConnectingDetailVlw);
  } else {
    setBitmap(&kConnectingGfxDetail);
  }
}

/** SSID on one line; truncate with … if wider than kConnectingTextMaxWidthPx. */
void fitSsidLine() {
  strncpy(s_ssid_line, s_connecting_ssid, sizeof(s_ssid_line) - 1);
  s_ssid_line[sizeof(s_ssid_line) - 1] = '\0';
  applyConnectingDetailStyle();
  if (tft.textWidth(s_ssid_line) <= kConnectingTextMaxWidthPx) {
    return;
  }
  const size_t len = strlen(s_connecting_ssid);
  for (size_t n = len; n > 0; --n) {
    snprintf(s_ssid_line, sizeof(s_ssid_line), "%.*s…", static_cast<int>(n),
             s_connecting_ssid);
    if (tft.textWidth(s_ssid_line) <= kConnectingTextMaxWidthPx) {
      return;
    }
  }
  strncpy(s_ssid_line, "…", sizeof(s_ssid_line) - 1);
  s_ssid_line[sizeof(s_ssid_line) - 1] = '\0';
}

void drawSpinnerTrack();

void drawConnectingText() {
  tft.fillScreen(config::kUiBg);
  drawSpinnerTrack();

  tft.setTextDatum(textdatum_t::middle_center);

  applyConnectingDetailStyle();
  const int detail_h = tft.fontHeight();
  const int total_h = detail_h * 2 + kLineGap;
  const int block_top = (config::kDisplayHeight - total_h) / 2;
  constexpr int kPanelPadY = config::uiPx(8);
  tft.fillRect(kCenterX - kConnectingTextMaxWidthPx / 2, block_top - kPanelPadY,
               kConnectingTextMaxWidthPx, total_h + kPanelPadY * 2, config::kUiBg);

  int y = block_top;
  tft.setTextColor(config::kUiDim, config::kUiBg);
  tft.drawString("Connecting to", kCenterX, y + detail_h / 2);
  y += detail_h + kLineGap;
  tft.setTextColor(config::kUiText, config::kUiBg);
  tft.drawString(s_ssid_line, kCenterX, y + detail_h / 2);

  s_connecting_text_drawn = true;
}

void drawSpinnerTrack() {
  tft.fillArc(kCenterX, kCenterY, kSpinnerRadius, kSpinnerRadius + 1, 0.0f, 360.0f,
              config::kUiLine);
}

void eraseSpinnerDots() {
  for (int i = 0; i < kSpinnerDotCount; ++i) {
    if (!s_spinner_dots[i].drawn) {
      continue;
    }
    tft.fillCircle(s_spinner_dots[i].x, s_spinner_dots[i].y, kSpinnerEraseRadius,
                   config::kUiBg);
    // Put back the bit of track the dot covered.
    const float half = 57.3f * (kSpinnerEraseRadius + 1) / kSpinnerRadius;
    tft.fillArc(kCenterX, kCenterY, kSpinnerRadius, kSpinnerRadius + 1,
                s_spinner_dots[i].deg - half, s_spinner_dots[i].deg + half, config::kUiLine);
    s_spinner_dots[i].drawn = false;
  }
}

void drawSpinnerDots() {
  constexpr float kDegToRad = 0.01745329252f;
  const float head_rad = s_spinner_angle_deg * kDegToRad;

  for (int i = 0; i < kSpinnerDotCount; ++i) {
    const float a = head_rad - static_cast<float>(i) * (6.283185307f / kSpinnerDotCount);
    const int x = kCenterX + static_cast<int>(std::lround(std::cos(a) * kSpinnerRadius));
    const int y = kCenterY + static_cast<int>(std::lround(std::sin(a) * kSpinnerRadius));

    // Accent green fading into the navy background along the tail.
    const int keep = 255 - i * 22;
    const uint8_t r = (50 * keep + 4 * (255 - keep)) / 255;
    const uint8_t g = (210 * keep + 16 * (255 - keep)) / 255;
    const uint8_t b = (106 * keep + 28 * (255 - keep)) / 255;
    tft.fillSmoothCircle(x, y, kSpinnerDotRadius, config::rgb565(r, g, b));

    s_spinner_dots[i].x = x;
    s_spinner_dots[i].y = y;
    s_spinner_dots[i].deg = a / kDegToRad;
    s_spinner_dots[i].drawn = true;
  }
}

}  // namespace

void statusScreenConnectingBegin(const char* ssid) {
  const char* name = (ssid != nullptr && ssid[0] != '\0') ? ssid : "network";
  strncpy(s_connecting_ssid, name, sizeof(s_connecting_ssid) - 1);
  s_connecting_ssid[sizeof(s_connecting_ssid) - 1] = '\0';
  fitSsidLine();
  s_spinner_angle_deg = -90.0f;
  for (auto& dot : s_spinner_dots) {
    dot.drawn = false;
  }
  s_connecting_text_drawn = false;
  drawConnectingText();
  drawSpinnerDots();
}

void statusScreenConnectingTick() {
  if (!s_connecting_text_drawn) {
    drawConnectingText();
  }
  eraseSpinnerDots();
  s_spinner_angle_deg += kSpinnerStepDeg;
  if (s_spinner_angle_deg >= 270.0f) {
    s_spinner_angle_deg -= 360.0f;
  }
  drawSpinnerDots();
}

void statusScreenSplash() {
  static char ver_line[16];
  snprintf(ver_line, sizeof(ver_line), "v%s", config::kFirmwareVersion);
  const TextLine lines[] = {
      {"Plane Radar", 1.3f, &kPortalGfxTitle, config::kUiAccent},
      {ver_line, 1.05f, &kPortalGfxBody, config::kUiText},
      {config::kBoardL ? "Model L" : "Model S", 0.95f, &kGfxBody, config::kUiDim},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]), config::uiPx(30));

  // The project logo (docs/logo/logo.svg): a green ring, a fading radar sweep
  // and a bright centre dot.
  const int cx = kCenterX;
  const int cy = config::uiPx(66);
  const int r = config::uiPx(30);
  tft.fillCircle(cx, cy, r, config::kUiBg);
  constexpr int kSlices = 24;
  for (int i = 0; i < kSlices; ++i) {
    const float alpha = 0.54f - 0.023f * i;
    const uint8_t cr = static_cast<uint8_t>(50 * alpha);
    const uint8_t cg = static_cast<uint8_t>(210 * alpha);
    const uint8_t cb = static_cast<uint8_t>(106 * alpha);
    const float a0 = 270.0f + 3.75f * i;
    tft.fillArc(cx, cy, 0, r - config::uiPx(2), a0, a0 + 4.2f, config::rgb565(cr, cg, cb));
  }
  tft.fillArc(cx, cy, r - config::uiPx(2), r, 0.0f, 360.0f, config::kUiAccent);
  tft.fillSmoothCircle(cx, cy, config::uiPx(3), config::rgb565(0, 255, 51));
}

void statusScreenPortal() {
  // Open the page by its fixed address: the .local name isn't found on many networks.
  const TextLine lines[] = {
      {"Wi-Fi setup", 1.15f, &kPortalGfxTitle, config::kUiAccent},
      {"1. Join network:", 1.05f, &kPortalGfxBody, config::kUiDim},
      {config::kPortalApName, 1.12f, &kPortalGfxEmphasis, config::kUiText},
      {"2. Open in browser:", 1.05f, &kPortalGfxBody, config::kUiDim},
      {"192.168.4.1", 1.12f, &kPortalGfxEmphasis, config::kUiText},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenConnectFailed() {
  const TextLine lines[] = {
      {"Could not connect", 1.15f, &kGfxTitle, config::kUiWarn},
      {"Needs 2.4 GHz WiFi", 1.0f, &kGfxBody, config::kUiText},
      {"Check the password", 1.0f, &kGfxBody, config::kUiText},
      {"Hold button 20 s", 1.0f, &kGfxBody, config::kUiDim},
      {"to start again", 1.0f, &kGfxBody, config::kUiDim},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenWifiReset() {
  const TextLine lines[] = {
      {"Wi-Fi reset", 1.15f, &kPortalGfxTitle, config::kUiAccent},
      {"Restarting...", 1.05f, &kPortalGfxBody, config::kUiDim},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]));
}

void statusScreenUpdating(int percent) {
  static char pct_line[8];
  const int pct = percent < 0 ? 0 : percent > 100 ? 100 : percent;
  snprintf(pct_line, sizeof(pct_line), "%d%%", pct);
  const TextLine lines[] = {
      {"Updating", 1.15f, &kPortalGfxTitle, config::kUiAccent},
      {pct_line, 1.3f, &kPortalGfxEmphasis, config::kUiText},
      {"Please wait", 0.95f, &kGfxBody, config::kUiDim},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]));
  // Progress ring over the edge ring, clockwise from the top.
  if (pct >= 100) {
    tft.fillArc(kCenterX, kCenterY, config::uiPx(114), config::uiPx(117), 0.0f, 360.0f,
                config::kUiAccent);
  } else if (pct > 0) {
    tft.fillArc(kCenterX, kCenterY, config::uiPx(114), config::uiPx(117), 270.0f,
                270.0f + 3.6f * pct, config::kUiAccent);
  }
}

namespace {

/** The grey line under the address: "Settings page", or the tap prompt with a
 *  countdown to when the screen moves on by itself. */
void drawConnectedLine(bool wait_for_tap, int countdown_s, bool update_waiting = false) {
  const int y = config::uiPx(201);
  // Kept narrow so it never touches the ring round the edge of the screen.
  constexpr int kLineMaxW = 140;
  tft.fillRect(kCenterX - config::uiPx(kLineMaxW / 2 + 2), y - config::uiPx(11),
               config::uiPx(kLineMaxW + 4), config::uiPx(22), config::kUiBg);
  tft.setTextColor(update_waiting && !wait_for_tap ? config::kUiAccent : config::kUiDim,
                   config::kUiBg);
  tft.setTextDatum(textdatum_t::middle_center);
  char line[40];
  if (!wait_for_tap) {
    snprintf(line, sizeof(line), update_waiting ? "Update available" : "Settings page");
  } else if (countdown_s >= 0) {
    snprintf(line, sizeof(line), "Tap, or wait %d:%02d", countdown_s / 60,
             countdown_s % 60);
  } else {
    snprintf(line, sizeof(line), "Tap to continue");
  }
  // The font's own size is crisp; a scaled-down one comes out ragged, so only
  // shrink it if the line would not fit.
  if (displayFontIsSmooth()) {
    float size = 1.0f;
    setSmoothExact(size);
    while (tft.textWidth(line) > config::uiPx(kLineMaxW) && size > 0.6f) {
      size -= 0.05f;
      setSmoothExact(size);
    }
  } else {
    setBitmap(&kConnectingGfxDetail);
  }
  tft.drawString(line, kCenterX, y);
}

}  // namespace

void statusScreenConnectedCountdown(int countdown_s) {
  drawConnectedLine(true, countdown_s);
}

void statusScreenConnected(const char* ip, bool wait_for_tap, int countdown_s,
                           bool update_waiting) {
  // Black like the radar, so it reads as part of starting up. The QR code
  // opens the settings page; the address underneath is the backup (the .local
  // name is left off: many networks can't resolve it).
  tft.fillScreen(config::kUiBg);
  drawEdgeRing();
  char url[40];
  snprintf(url, sizeof(url), "http://%s/radar", ip);
  // On a white card with rounded corners, to match the round screen.
  const int card = config::uiPx(124);
  const int pad = config::uiPx(8);
  const int card_x = kCenterX - card / 2;
  const int card_y = config::uiPx(32);  // clear of the ring at the top corners
  tft.fillRoundRect(card_x, card_y, card, card, config::uiPx(14), 0xFFFF);
  tft.qrcode(url, card_x + pad, card_y + pad, card - 2 * pad, 3, false);

  tft.setTextColor(config::kUiText, config::kUiBg);
  tft.setTextDatum(textdatum_t::middle_center);
  // The address, as large as fits the width left at that height of a round screen.
  const int max_w = config::uiPx(190);
  if (displayFontIsSmooth()) {
    float size = 1.0f;  // the font's own size is crisp; shrink only if needed
    setSmoothExact(size);
    while (tft.textWidth(ip) > max_w && size > 0.55f) {
      size -= 0.05f;
      setSmoothExact(size);
    }
  } else {
    setBitmap(&kPortalGfxEmphasis);
    if (tft.textWidth(ip) > max_w) setBitmap(&kPortalGfxBody);
  }
  tft.drawString(ip, kCenterX, config::uiPx(175));

  drawConnectedLine(wait_for_tap, countdown_s, update_waiting);
}

void statusScreenSetLocation(const char* ip) {
  const TextLine lines[] = {
      {"Set your location", 1.15f, &kPortalGfxTitle, config::kUiAccent},
      {"Open the settings page:", 0.95f, &kConnectingGfxDetail, config::kUiDim},
      {ip, 1.0f, &kPortalGfxBody, config::kUiText},
      {"and choose where you are", 0.95f, &kConnectingGfxDetail, config::kUiDim},
      {"Tap to continue", 0.85f, &kConnectingGfxDetail, config::kUiDim},
  };
  drawTextBlock(lines, sizeof(lines) / sizeof(lines[0]));
}
