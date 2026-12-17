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
};

// Font helpers that scale text for this build's screen.
void setSmooth(float size) {
  displayFontSetSmoothSize(tft, size * config::kUiScale / kVlwFontScale);
}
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

void drawTextBlock(uint16_t bg, uint16_t fg, const TextLine* lines, size_t count) {
  tft.fillScreen(bg);
  tft.setTextColor(fg, bg);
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

  int y = (config::kDisplayHeight - total_h) / 2;
  for (size_t i = 0; i < count; ++i) {
    applyLineStyle(lines[i]);
    const int h =
        displayFontIsSmooth() ? lineHeightVlw(lines[i].vlw_size)
                              : lineHeightGfx(lines[i].gfx_font);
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

void drawConnectingText() {
  tft.fillScreen(config::kColorBlack);

  tft.setTextDatum(textdatum_t::middle_center);
  tft.setTextColor(config::kTextOnBlack, config::kColorBlack);

  applyConnectingDetailStyle();
  const int detail_h = tft.fontHeight();
  const int total_h = detail_h * 2 + kLineGap;
  const int block_top = (config::kDisplayHeight - total_h) / 2;
  constexpr int kPanelPadY = config::uiPx(8);
  tft.fillRect(kCenterX - kConnectingTextMaxWidthPx / 2, block_top - kPanelPadY,
               kConnectingTextMaxWidthPx, total_h + kPanelPadY * 2, config::kColorBlack);

  int y = block_top;
  tft.drawString("Connecting to", kCenterX, y + detail_h / 2);
  y += detail_h + kLineGap;
  tft.drawString(s_ssid_line, kCenterX, y + detail_h / 2);

  s_connecting_text_drawn = true;
}

void eraseSpinnerDots() {
  for (int i = 0; i < kSpinnerDotCount; ++i) {
    if (!s_spinner_dots[i].drawn) {
      continue;
    }
    tft.fillCircle(s_spinner_dots[i].x, s_spinner_dots[i].y, kSpinnerEraseRadius,
                   config::kColorBlack);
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

    const int fade = 255 - i * 22;
    const uint16_t color = tft.color565(0, fade, 0);
    tft.fillSmoothCircle(x, y, kSpinnerDotRadius, color);

    s_spinner_dots[i].x = x;
    s_spinner_dots[i].y = y;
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

void statusScreenPortal() {
  const TextLine lines[] = {
      {"Wi-Fi setup", 1.15f, &kPortalGfxTitle},
      {"1. Join network:", 1.05f, &kPortalGfxBody},
      {config::kPortalApName, 1.12f, &kPortalGfxEmphasis},
      {"2. Open in browser:", 1.05f, &kPortalGfxBody},
      {config::kPortalHostUrl, 1.12f, &kPortalGfxEmphasis},
      {"or 192.168.4.1", 1.0f, &kPortalGfxBody},
  };
  drawTextBlock(config::kColorYellow, config::kTextOnYellow, lines,
                sizeof(lines) / sizeof(lines[0]));
}

void statusScreenConnectFailed() {
  const TextLine lines[] = {
      {"Could not connect", 1.15f, &kGfxTitle},
      {"Needs 2.4 GHz WiFi", 1.0f, &kGfxBody},
      {"Check the password", 1.0f, &kGfxBody},
      {"Hold button 20 s", 1.0f, &kGfxBody},
      {"to start again", 1.0f, &kGfxBody},
  };
  drawTextBlock(config::kColorYellow, config::kTextOnYellow, lines,
                sizeof(lines) / sizeof(lines[0]));
}

void statusScreenWifiReset() {
  const TextLine lines[] = {
      {"Wi-Fi reset", 1.15f, &kPortalGfxTitle},
      {"Restarting...", 1.05f, &kPortalGfxBody},
  };
  drawTextBlock(config::kColorYellow, config::kTextOnYellow, lines,
                sizeof(lines) / sizeof(lines[0]));
}

void statusScreenUpdating(int percent) {
  static char pct_line[8];
  snprintf(pct_line, sizeof(pct_line), "%d%%", percent < 0 ? 0 : percent > 100 ? 100 : percent);
  const TextLine lines[] = {
      {"Updating", 1.15f, &kPortalGfxTitle},
      {pct_line, 1.3f, &kPortalGfxEmphasis},
      {"Please wait", 0.95f, &kGfxBody},
  };
  drawTextBlock(config::kColorBlack, config::kTextOnBlack, lines,
                sizeof(lines) / sizeof(lines[0]));
}

void statusScreenConnected(const char* ip, bool wait_for_tap) {
  // Black like the radar, so it reads as part of starting up. The QR code
  // opens the settings page; the address underneath is the backup (the .local
  // name is left off: many networks can't resolve it).
  tft.fillScreen(config::kColorBlack);
  char url[40];
  snprintf(url, sizeof(url), "http://%s/radar", ip);
  const int q = config::uiPx(120);
  tft.qrcode(url, kCenterX - q / 2, config::uiPx(26), q, 3, true);

  tft.setTextColor(config::kTextOnBlack, config::kColorBlack);
  tft.setTextDatum(textdatum_t::middle_center);
  // The address, as large as fits the width left at that height of a round screen.
  const int max_w = config::uiPx(190);
  if (displayFontIsSmooth()) {
    float size = 0.95f;
    setSmooth(size);
    while (tft.textWidth(ip) > max_w && size > 0.55f) {
      size -= 0.05f;
      setSmooth(size);
    }
  } else {
    setBitmap(&kPortalGfxEmphasis);
    if (tft.textWidth(ip) > max_w) setBitmap(&kPortalGfxBody);
  }
  tft.drawString(ip, kCenterX, config::uiPx(168));

  if (displayFontIsSmooth()) {
    setSmooth(0.7f);
  } else {
    setBitmap(&kConnectingGfxDetail);
  }
  tft.drawString(wait_for_tap ? "Tap to continue" : "Settings page", kCenterX,
                 config::uiPx(198));
}

void statusScreenSetLocation(const char* ip) {
  const TextLine lines[] = {
      {"Set your location", 1.15f, &kPortalGfxTitle},
      {"Open the settings page:", 0.95f, &kConnectingGfxDetail},
      {ip, 1.0f, &kPortalGfxBody},
      {"and choose where you are", 0.95f, &kConnectingGfxDetail},
      {"Tap to continue", 0.85f, &kConnectingGfxDetail},
  };
  drawTextBlock(config::kColorBlack, config::kTextOnBlack, lines,
                sizeof(lines) / sizeof(lines[0]));
}
