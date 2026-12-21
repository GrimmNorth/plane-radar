/**
 * Plane Radar — WiFi setup, then radar UI on the round GC9A01 display.
 */

#include <Arduino.h>
#include <WiFi.h>

#include "config.h"
#include "hardware/display.h"
#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/remote.h"
#include "services/sky_stats.h"
#include "services/radar_location.h"
#include "services/route_lookup.h"
#include "services/updater.h"
#include "services/watchdog.h"
#include "services/wifi_setup.h"
#include "ui/radar_display.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"
#include "ui/status_screens.h"

namespace {

bool g_radar_visible = false;
unsigned long g_wifi_down_since = 0;
unsigned long g_last_reconnect_ms = 0;
unsigned long g_last_redraw_ms = 0;

// Stack for the download task (secure fetches, route lookups, updates).
constexpr uint32_t kFetchTaskStack = 12288;

// After connecting at boot, the IP address stays on screen this long (a tap
// dismisses it). After WiFi setup it waits for a tap, with a countdown, so a
// radar with no button (or nobody looking) still goes on to show planes.
constexpr unsigned long kIpScreenMs = 10000;
constexpr unsigned long kIpScreenSetupMs = 180000;
// Shown again by a 3-10 s hold: waits for a tap, with a limit.
constexpr unsigned long kIpScreenRecallMs = 60000;
unsigned long g_ip_screen_until_ms = 0;
// Countdown on the address screen: the deadline it was drawn for, and the
// seconds last shown (so it redraws once a second, and not on other screens).
unsigned long g_ip_countdown_until_ms = 0;
int g_ip_countdown_shown = -1;

/** Start a countdown on the address screen that was just drawn. */
void startIpCountdown() {
  g_ip_countdown_until_ms = g_ip_screen_until_ms;
  g_ip_countdown_shown = -1;
}

void updateIpCountdown() {
  if (g_ip_countdown_until_ms == 0 || g_ip_countdown_until_ms != g_ip_screen_until_ms) {
    return;
  }
  const long left_ms = static_cast<long>(g_ip_screen_until_ms - millis());
  const int secs = left_ms <= 0 ? 0 : static_cast<int>((left_ms + 999) / 1000);
  if (secs == g_ip_countdown_shown) return;
  g_ip_countdown_shown = secs;
  statusScreenConnectedCountdown(secs);
}
// After the address screen: remind that the location isn't set yet (once per boot).
constexpr unsigned long kLocationPromptMs = 20000;
bool g_location_prompt_pending = false;

// Night mode: panel off inside the scheduled window; a tap peeks for a minute.
constexpr unsigned long kNightPeekMs = 60000;
bool g_asleep = false;
int g_update_pct = -1;  // last percentage drawn on the update screen (-1 none)
unsigned long g_peek_until_ms = 0;
unsigned long g_last_night_check_ms = 0;
// Quiet boot: after an unattended restart (nightly, watchdog) with night mode
// on, the screen stays dark until the clock is set and night mode has checked
// the time, so a 4am restart doesn't light up the room.
bool g_quiet_boot = false;
unsigned long g_quiet_since_ms = 0;
constexpr unsigned long kQuietBootMaxMs = 90UL * 1000UL;

void endQuietBoot(bool wake) {
  if (!g_quiet_boot) return;
  g_quiet_boot = false;
  g_last_night_check_ms = 0;  // check night mode straight away
  if (wake && g_asleep) {
    ui::radarDisplayWake();
    g_asleep = false;
    g_radar_visible = false;  // forces a full redraw
  }
}

void showRadarIfConnected() {
  if (WiFi.status() != WL_CONNECTED) {
    g_radar_visible = false;
    return;
  }
  ui::radarDisplayDraw();
  g_radar_visible = true;
}

void onRangeTap() {
  ui::radar::rangeNext();
  char range_label[12];
  ui::radar::formatCurrentRing3Label(range_label, sizeof(range_label));
  Serial.printf("Range: %s (outer ~%.0f km)\n", range_label,
                ui::radar::rangeCurrent().outer_km);

  ui::radarShowRangeToast();
  if (g_radar_visible && WiFi.status() == WL_CONNECTED) {
    ui::radarDisplayDraw();
  }
}

// Plane info mode ends after this long without a tap.
constexpr unsigned long kInfoIdleMs = 10000;
unsigned long g_info_until_ms = 0;
int g_hold_hint = 0;

void redrawIfVisible();
bool ipScreenShowing();
void redrawIfVisible() {
  if (g_radar_visible && !g_asleep && !ipScreenShowing() &&
      WiFi.status() == WL_CONNECTED) {
    ui::radarDisplayRefreshAircraft();
    g_last_redraw_ms = millis();
  }
}

// True while the "Connected / IP address" screen is up after boot.
bool ipScreenShowing() {
  return g_ip_screen_until_ms != 0 && !g_asleep &&
         static_cast<long>(millis() - g_ip_screen_until_ms) < 0;
}

void handleBootButton() {
  // The 20 s reset only works from the radar view: in plane info a long hold
  // is for looking at the globe.
  if (!ui::radarInfoActive()) {
    bootButtonPollLongPress();
  }

  // While held: say what letting go will do, then count down to the reset.
  // In plane info a hold goes one screen deeper instead: the globe of the
  // plane's route, then (held again on the globe) a QR code for the plane.
  // They stay up after letting go; a tap goes back to the card, and the idle
  // timer ends plane info as usual.
  const unsigned long held = bootButtonHeldMs();
  const bool pressed = g_radar_visible && !g_asleep && !g_quiet_boot &&
                       held >= config::kBootInfoHoldMs;
  const bool in_info = ui::radarInfoActive();
  const bool holding = pressed && !in_info && held < config::kBootResetHoldMs;
  static bool s_hold_handled = false;
  if (!pressed) {
    s_hold_handled = false;
  } else if (in_info && !s_hold_handled) {
    s_hold_handled = true;  // one step per hold, however long it lasts
    if (ui::radarInfoQr()) {
      // Already the deepest screen.
    } else if (ui::radarInfoGlobe()) {
      ui::radarInfoSetGlobe(false);
      ui::radarInfoSetQr(true);
    } else {
      ui::radarInfoSetGlobe(true);
    }
    g_info_until_ms = millis() + kInfoIdleMs;
    redrawIfVisible();
  }
  int hint = 0;
  if (holding) {
    const unsigned long left = config::kBootResetHoldMs - held;
    if (held < config::kBootInfoMaxMs) {
      hint = -1;
    } else if (held < config::kBootAddrMaxMs) {
      hint = -2;  // let go now: show the IP address
    } else if (left <= config::kBootResetCountdownMs) {
      hint = static_cast<int>((left + 999UL) / 1000UL);  // only the last stretch
    }
  }
  if (hint != g_hold_hint) {
    g_hold_hint = hint;
    ui::radarSetHoldHint(hint);
    redrawIfVisible();
  }

  if (bootButtonConsumeHold()) {
    if (ipScreenShowing()) {
      g_ip_screen_until_ms = 0;  // done reading the address
      redrawIfVisible();
      return;
    }
    if (g_quiet_boot) {
      endQuietBoot(true);
      return;
    }
    if (g_asleep) {
      g_peek_until_ms = millis() + kNightPeekMs;
      g_last_night_check_ms = 0;
      return;
    }
    // Hold: change the range. (In plane info the hold already took its step
    // when it began; letting go just restarts the idle timer.)
    if (ui::radarInfoActive()) {
      g_info_until_ms = millis() + kInfoIdleMs;
    } else {
      onRangeTap();
    }
    return;
  }

  if (ui::radarInfoActive() &&
      static_cast<long>(millis() - g_info_until_ms) >= 0) {
    ui::radarInfoStop();
    redrawIfVisible();
  }

  if (bootButtonConsumeAddrHold() && !g_quiet_boot && !g_asleep &&
      !ui::radarInfoActive() && WiFi.status() == WL_CONNECTED) {
    // Held about 3-10 s and let go: show the address again.
    char ip[20];
    snprintf(ip, sizeof(ip), "%s", WiFi.localIP().toString().c_str());
    g_ip_screen_until_ms = millis() + kIpScreenRecallMs;
    statusScreenConnected(ip, true, static_cast<int>(kIpScreenRecallMs / 1000UL));
    startIpCountdown();
    return;
  }

  if (bootButtonConsumeTap()) {
    if (ipScreenShowing()) {
      g_ip_screen_until_ms = 0;  // done reading the address
      redrawIfVisible();
      return;
    }
    if (g_quiet_boot) {
      endQuietBoot(true);  // someone's there: show the radar
      return;
    }
    if (g_asleep) {
      // Night mode: wake for a minute instead of changing anything.
      g_peek_until_ms = millis() + kNightPeekMs;
      g_last_night_check_ms = 0;
      return;
    }
    // Tap: plane info (nearest plane first), then the next plane out each
    // tap; past the furthest it goes back to the radar.
    if (ui::radarInfoActive()) {
      if (ui::radarInfoGlobe() || ui::radarInfoQr()) {
        // Back from the globe or QR to the same plane's card.
        ui::radarInfoSetGlobe(false);
        ui::radarInfoSetQr(false);
      } else {
        ui::radarInfoNext();
      }
    } else {
      ui::radarInfoStart();
      Serial.println("Plane info: on");
    }
    g_info_until_ms = millis() + kInfoIdleMs;
    redrawIfVisible();
  }
}

// L: set the backlight to the brightness setting, or the night level.
void applyBrightness(bool night_dim) {
  if (!config::kHasBacklight) return;
  const ui::radar::Settings& s = ui::radar::settings();
  const uint8_t pct = night_dim ? s.night_dim : s.brightness;
  const uint8_t level = static_cast<uint8_t>((pct * 255U + 50U) / 100U);
  if (tft.getBrightness() != level) tft.setBrightness(level);
}

void updateNightMode() {
  if (g_quiet_boot) {
    struct tm now;
    if (services::clock::localTime(&now)) {
      endQuietBoot(false);  // clock set: let night mode decide below
    } else if (millis() - g_quiet_since_ms >= kQuietBootMaxMs) {
      Serial.println("Quiet boot: no time yet, screen on");
      endQuietBoot(true);
      return;
    } else {
      return;
    }
  }
  if (millis() - g_last_night_check_ms < 1000UL && g_last_night_check_ms != 0) {
    return;
  }
  g_last_night_check_ms = millis();
  const bool peeking = static_cast<long>(millis() - g_peek_until_ms) < 0;
  const bool night = services::clock::inNightWindow() && !peeking;
  // L: night mode can dim the screen instead of switching it off.
  const bool dim = config::kHasBacklight && ui::radar::settings().night_dim > 0;
  if (night && !dim && !g_asleep) {
    Serial.println("Screen off (night mode)");
    ui::radarDisplaySleep();
    g_asleep = true;
  } else if ((!night || dim) && g_asleep) {
    Serial.println("Screen on");
    ui::radarDisplayWake();
    g_asleep = false;
    g_radar_visible = false;  // forces a full redraw
  }
  if (!g_asleep) applyBrightness(night && dim);
}

// Boot memory checkpoints: shows which step splits the big free block.
void bootHeap(const char* what) {
  Serial.printf("boot heap after %s: %u KB free, largest block %u KB\n", what,
                static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
                static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
}

// ADS-B fetch runs on its own task: the HTTPS request blocks for ~1-2 s, and
// keeping it off the main loop lets the radar keep redrawing (dead-reckoned) at
// 4 Hz throughout. The task publishes into the shared aircraft buffer under a
// lock; the render loop reads a snapshot.
void adsbFetchTask(void*) {
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      // Updates first, while the last cycle's connections have long closed
      // and memory has settled (same task: never two downloads at once).
      services::watchdog::waitForPage(4000);  // never peak with a page send
      services::updater::loop();
      services::watchdog::waitForPage(4000);
      const bool ok = services::adsb::fetchUpdate(
          services::location::lat(), services::location::lon(),
          ui::radar::fetchRadiusKm());
      // Routes change rarely: look up a few new callsigns per cycle
      // (nearest first; results are cached).
      // Fewer lookups (each is a secure connection) when memory is tight.
      if (ok && ui::radar::showRoutes()) {
        services::routes::lookupMissing(ESP.getMaxAllocHeap() < 34000 ? 1 : 4);
      }
      if (ok) {
        // Not counted until the location is set: the planes near the default
        // place are not the user's, and would sit in today's records.
        if (!services::location::isFactoryDefault()) services::stats::update();
        services::updater::markHealthy();  // a fresh update proved itself
      }
      // How close the task has come to its stack limit (ESP-IDF reports
      // bytes), to size kFetchTaskStack with a margin.
      services::watchdog::noteFetchStackSpare(uxTaskGetStackHighWaterMark(nullptr));
      services::watchdog::sampleHeap();
      {
        static int n = 0;
        if (n < 3) {
          ++n;
          bootHeap(n == 1 ? "first fetch" : (n == 2 ? "second fetch" : "third fetch"));
        }
      }
    }
    // Wait for the next fetch, answering the plane info card's route
    // requests meanwhile so it doesn't sit "looking up" for seconds.
    const unsigned long next_ms = millis() + config::kAdsbFetchIntervalMs;
    while (static_cast<long>(millis() - next_ms) < 0) {
      if (services::adsb::takeRefreshRequest()) break;  // location changed
      if (WiFi.status() == WL_CONNECTED) services::routes::lookupWanted();
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.printf("Plane Radar v%s\n", config::kFirmwareVersion);
  services::watchdog::init();
  services::updater::init();
  bootHeap("start");

  bootButtonInit();
  ui::radar::optionsInit();  // before the display: night mode decides quiet boot
  bootHeap("settings");
  displayInit();
  bootHeap("display");
  ui::radarDisplayPrepare();
  bootHeap("frame buffer");
  if (services::watchdog::quietBoot() && ui::radar::settings().night) {
    Serial.println("Quiet boot: screen stays dark until night mode has checked");
    ui::radarDisplaySleep();
    g_asleep = true;
    g_quiet_boot = true;
    g_quiet_since_ms = millis();
  } else {
    applyBrightness(false);  // L: backlight on at the brightness setting
    statusScreenSplash();
    delay(2800);  // long enough to read the version
  }
  if (wifiShowsSetupScreenOnBoot()) {
    statusScreenPortal();
  }
  services::location::init();
  ui::radar::rangeInit();
  services::adsb::init();
  services::routes::init();
  services::stats::init();
  bootHeap("services");

  const bool online = wifiSetupConnect();
  bootHeap("WiFi");
  bootButtonConsumeHold();  // a press during setup isn't a plane info request
  bootButtonConsumeTap();   // ...nor should it skip the IP address screen
  if (g_quiet_boot) {
    if (online) {
      ui::radarDisplaySleep();  // dark again if the setup portal woke it
      g_quiet_since_ms = millis();
    } else {
      endQuietBoot(true);  // no WiFi: show the error screen
    }
  }
  if (online) {
    services::clock::begin();
    bootHeap("clock");
    if (!g_asleep) {
      // Show the address for a few seconds: .local names don't resolve on
      // every computer, so this is the easy way to find the settings page.
      char ip[20];
      snprintf(ip, sizeof(ip), "%s", WiFi.localIP().toString().c_str());
      const bool just_set_up = wifiPortalUsedThisBoot();
      g_ip_screen_until_ms =
          millis() + (just_set_up ? kIpScreenSetupMs : kIpScreenMs);
      statusScreenConnected(ip, just_set_up,
                            just_set_up ? static_cast<int>(kIpScreenSetupMs / 1000UL) : -1,
                            services::updater::updateWaiting());
      if (just_set_up) startIpCountdown();
      g_location_prompt_pending = services::location::isFactoryDefault();
    }
  }

  // Start the background ADS-B fetch (pinned to core 0, away from the render
  // loop on core 1). It checks Wi-Fi state each cycle.
  xTaskCreatePinnedToCore(adsbFetchTask, "adsb", kFetchTaskStack, nullptr, 1,
                          nullptr, 0);
  bootHeap("fetch task");
}

void loop() {
  handleBootButton();
  wifiLoop();
  services::watchdog::loop();

  if (WiFi.status() != WL_CONNECTED) {
    if (g_radar_visible) {
      Serial.println("WiFi lost — will reconnect");
      g_radar_visible = false;
    }

    if (g_wifi_down_since == 0) {
      g_wifi_down_since = millis();
    }
    if (g_quiet_boot && millis() - g_quiet_since_ms >= kQuietBootMaxMs) {
      endQuietBoot(true);  // WiFi trouble: show it rather than stay dark
    }

    const unsigned long down_ms = millis() - g_wifi_down_since;
    if (down_ms >= config::kWifiDownGraceMs &&
        millis() - g_last_reconnect_ms >= config::kWifiReconnectIntervalMs) {
      g_last_reconnect_ms = millis();
      if (wifiReconnect()) {
        g_wifi_down_since = 0;
        showRadarIfConnected();
      }
    }
  } else {
    g_wifi_down_since = 0;
    services::clock::begin();  // no-op once started
    updateNightMode();
    const bool downloading = services::updater::status().state ==
                             services::updater::State::kDownloading;
    if (!downloading) g_update_pct = -1;  // next download draws its screen again
    if (ipScreenShowing()) {
      // Still showing the IP address screen (with its countdown, if it has one).
      updateIpCountdown();
    } else if (g_location_prompt_pending && !g_asleep) {
      g_location_prompt_pending = false;
      // Look again now: the location may have been set from the settings page
      // while the address screen was up.
      if (services::location::isFactoryDefault()) {
        char ip[20];
        snprintf(ip, sizeof(ip), "%s", WiFi.localIP().toString().c_str());
        statusScreenSetLocation(ip);
        g_ip_screen_until_ms = millis() + kLocationPromptMs;
      }
    } else if (g_asleep) {
      g_ip_screen_until_ms = 0;
      // Screen off: keep fetching (stats, alerts) but don't draw.
    } else if (!g_radar_visible) {
      g_ip_screen_until_ms = 0;
      showRadarIfConnected();
    } else if (downloading) {
      // Firmware download: a still screen with the percentage, redrawn every
      // 10%, so all the processor time goes to the download. The radar comes
      // back by itself if the update fails.
      const int pct = services::updater::status().progress;
      if (g_update_pct < 0 || pct / 10 != g_update_pct / 10) {
        statusScreenUpdating(pct);
        g_update_pct = pct;
      }
    } else if (millis() - g_last_redraw_ms >=
               (ui::radarInfoGlobe() || ui::radarInfoQr()
                    ? config::kGlobeRedrawIntervalMs
                    : ((ui::radar::settings().sweep && !ui::radarInfoActive()) ||
                       ui::radarEdgeAlertPulsing())
                          ? config::kRadarSweepRedrawIntervalMs
                          : config::kRadarRedrawIntervalMs)) {
      // Redraw at 4 Hz with dead-reckoned positions; the ADS-B fetch runs on
      // its own task (adsbFetchTask).
      g_last_redraw_ms = millis();
      ui::radarDisplayRefreshAircraft();
    }
  }

  delay(10);
}
