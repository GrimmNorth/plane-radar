#include "services/watchdog.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_system.h>

#include <atomic>
#include <ctime>

#include "services/adsb_client.h"
#include "services/clock.h"
#include "ui/radar_options.h"

namespace services::watchdog {

namespace {

/** No successful fetch for this long (with WiFi up) means something is stuck. */
constexpr unsigned long kNoDataMs = 3UL * 60UL * 1000UL;
/** After this many no-data restarts in a row, the feeds are probably down. */
constexpr uint8_t kNoDataStreakMax = 3;
/** ...so wait this long before trying again. */
constexpr unsigned long kNoDataBackoffMs = 30UL * 60UL * 1000UL;
/** A TLS handshake needs ~40 KB in one piece; below this nothing will load. */
constexpr uint32_t kLowBlockBytes = 20000;
/** How long memory must stay that low before restarting. */
constexpr unsigned long kLowMemoryMs = 2UL * 60UL * 1000UL;
/** Don't do the nightly restart unless we've been up at least this long. */
constexpr unsigned long kNightlyMinUptimeMs = 60UL * 60UL * 1000UL;
constexpr unsigned long kCheckEveryMs = 5000UL;

enum Reason : uint8_t {
  kNone = 0,
  kNoData = 1,
  kLowMemory = 2,
  kNightly = 3,
  kUpdate = 4,
};

constexpr uint32_t kMagic = 0x52414452;  // "RADR"

// Survives esp_restart() but not a power cycle.
RTC_NOINIT_ATTR uint32_t s_rtc_magic;
RTC_NOINIT_ATTR uint8_t s_rtc_reason;
RTC_NOINIT_ATTR uint32_t s_rtc_streak_magic;
RTC_NOINIT_ATTR uint8_t s_rtc_nodata_streak;  // no-data restarts in a row
constexpr uint32_t kStreakMagic = 0x53545231;  // "STR1"
bool s_quiet_boot = false;

const char* s_last_reason = "Power on";
unsigned long s_wifi_up_since = 0;
unsigned long s_low_since = 0;
unsigned long s_last_check_ms = 0;

[[noreturn]] void restart(Reason reason, const char* text) {
  Serial.printf("watchdog: restarting (%s), heap %u KB, block %u KB\n", text,
                static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
                static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
  s_rtc_magic = kMagic;
  s_rtc_reason = reason;
  if (reason == kNoData && s_rtc_nodata_streak < 255) ++s_rtc_nodata_streak;
  delay(200);
  esp_restart();
  for (;;) {
  }
}

}  // namespace

void init() {
  const esp_reset_reason_t hw = esp_reset_reason();
  if (s_rtc_streak_magic != kStreakMagic || hw == ESP_RST_POWERON ||
      hw == ESP_RST_BROWNOUT) {
    s_rtc_streak_magic = kStreakMagic;
    s_rtc_nodata_streak = 0;
  }
  if (s_rtc_magic == kMagic && hw == ESP_RST_SW) {
    // Restarts we did ourselves happen unattended (often at night): boot
    // with the screen dark until night mode has had its say.
    s_quiet_boot = s_rtc_reason == kNoData || s_rtc_reason == kLowMemory ||
                   s_rtc_reason == kNightly || s_rtc_reason == kUpdate;
    switch (s_rtc_reason) {
      case kNoData: s_last_reason = "Watchdog: no aircraft data"; break;
      case kLowMemory: s_last_reason = "Watchdog: low memory"; break;
      case kNightly: s_last_reason = "Nightly restart"; break;
      case kUpdate: s_last_reason = "Firmware update"; break;
      default: s_last_reason = "Restarted"; break;
    }
  } else {
    switch (hw) {
      case ESP_RST_POWERON: s_last_reason = "Power on"; break;
      case ESP_RST_SW: s_last_reason = "Restarted"; break;
      case ESP_RST_PANIC: s_last_reason = "Crash"; break;
      case ESP_RST_INT_WDT:
      case ESP_RST_TASK_WDT:
      case ESP_RST_WDT: s_last_reason = "Hardware watchdog"; break;
      case ESP_RST_BROWNOUT: s_last_reason = "Power dip (brownout)"; break;
      case ESP_RST_EXT: s_last_reason = "Reset button"; break;
      default: s_last_reason = "Other"; break;
    }
  }
  s_rtc_magic = 0;
  s_rtc_reason = kNone;
  Serial.printf("Last restart: %s\n", s_last_reason);
}

void loop() {
  sampleHeap();
  const unsigned long now = millis();
  if (now - s_last_check_ms < kCheckEveryMs) return;
  s_last_check_ms = now;

  // --- Low memory (sustained) ---
  if (ESP.getMaxAllocHeap() < kLowBlockBytes) {
    if (s_low_since == 0) s_low_since = now;
    if (now - s_low_since >= kLowMemoryMs) restart(kLowMemory, "low memory");
  } else {
    s_low_since = 0;
  }

  // --- No data while WiFi is up ---
  if (WiFi.status() == WL_CONNECTED) {
    if (s_wifi_up_since == 0) s_wifi_up_since = now;
    const unsigned long last = adsb::lastUpdateMs();
    if (last != 0) s_rtc_nodata_streak = 0;  // data flows again
    const unsigned long limit = s_rtc_nodata_streak >= kNoDataStreakMax
                                    ? kNoDataBackoffMs
                                    : kNoDataMs;
    // Measure from whichever is later: WiFi coming up or the last good fetch.
    const unsigned long since =
        (last != 0 && static_cast<long>(last - s_wifi_up_since) > 0)
            ? last
            : s_wifi_up_since;
    if (now - since >= limit) restart(kNoData, "no aircraft data");
  } else {
    s_wifi_up_since = 0;  // WiFi reconnect logic handles outages
  }

  // --- Nightly restart ---
  const ui::radar::Settings& s = ui::radar::settings();
  if (s.nightly_restart && now >= kNightlyMinUptimeMs) {
    struct tm t;
    if (clock::localTime(&t) && t.tm_hour == s.restart_hour && t.tm_min < 10) {
      restart(kNightly, "nightly");
    }
  }
}

namespace {
uint32_t s_min_block = 0;
uint32_t s_min_free = 0;
unsigned long s_last_sample_ms = 0;
std::atomic<int> s_page_busy{0};
}  // namespace

void sampleHeap() {
  const unsigned long now = millis();
  if (s_last_sample_ms != 0 && now - s_last_sample_ms < 250UL) return;
  s_last_sample_ms = now;
  const uint32_t block = ESP.getMaxAllocHeap();
  const uint32_t low = ESP.getMinFreeHeap();
  const bool new_block = s_min_block == 0 || block + 1024U <= s_min_block;
  const bool new_free = s_min_free == 0 || low + 1024U <= s_min_free;
  if (s_min_block == 0 || block < s_min_block) s_min_block = block;
  if (s_min_free == 0 || low < s_min_free) s_min_free = low;
  if (new_block || new_free) {
    Serial.printf("memory: lowest free %u KB, smallest block %u KB\n",
                  static_cast<unsigned>(s_min_free / 1024U),
                  static_cast<unsigned>(s_min_block / 1024U));
  }
}

uint32_t lowestFreeHeap() { return ESP.getMinFreeHeap(); }
uint32_t smallestBlock() { return s_min_block; }

void pageBegin() { s_page_busy.fetch_add(1); }
void pageEnd() { s_page_busy.fetch_sub(1); }
void waitForPage(unsigned long max_ms) {
  const unsigned long start = millis();
  while (s_page_busy.load() > 0 && millis() - start < max_ms) delay(50);
}

const char* lastRestartReason() { return s_last_reason; }

bool quietBoot() { return s_quiet_boot; }

void restartForUpdate() { restart(kUpdate, "firmware update"); }

namespace {
uint32_t s_fetch_stack_min = 0;
}  // namespace

void noteFetchStackSpare(uint32_t bytes) {
  if (s_fetch_stack_min == 0 || bytes < s_fetch_stack_min) {
    s_fetch_stack_min = bytes;
    Serial.printf("adsb task: lowest unused stack %u bytes\n",
                  static_cast<unsigned>(bytes));
  }
}

uint32_t fetchStackSpare() { return s_fetch_stack_min; }

}  // namespace services::watchdog
