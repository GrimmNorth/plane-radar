#include "services/sky_stats.h"

#include <Arduino.h>
#include <esp_attr.h>
#include <esp_system.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/radar_location.h"
#include "services/route_lookup.h"
#include "ui/radar_options.h"

namespace services::stats {

namespace {

/** A new log row is started if the aircraft was gone this long. */
constexpr unsigned long kLogRevisitMs = 15UL * 60UL * 1000UL;
/** Open-addressing set of (hashed) ICAO addresses seen today. */
constexpr size_t kSeenSlots = 1024;
constexpr uint32_t kPersistMagic = 0x53544154;  // "STAT"

/**
 * Everything that should survive a software restart (nightly restart,
 * watchdog, browser update). It lives in RTC memory, which keeps its contents
 * through esp_restart() but not a power cut. A checksum guards against
 * garbage after power-on or a crash mid-update.
 */
struct Persist {
  uint32_t magic;
  int32_t day_of_year;
  DayStats day;
  uint16_t seen[kSeenSlots];  // 0 = empty; 16-bit hash of the address
  LogEntry log[kLogSize];
  uint16_t log_head;  // next write
  uint16_t log_count;
  uint32_t check;
};
RTC_NOINIT_ATTR Persist s_p;

SemaphoreHandle_t s_mutex = nullptr;
DayStats& s_day = s_p.day;
uint16_t* const s_seen = s_p.seen;
LogEntry* const s_log = s_p.log;

uint32_t checksum() {
  // FNV-1a over everything except the checksum itself.
  const uint8_t* b = reinterpret_cast<const uint8_t*>(&s_p);
  const size_t n = offsetof(Persist, check);
  uint32_t h = 2166136261U;
  for (size_t i = 0; i < n; ++i) {
    h ^= b[i];
    h *= 16777619U;
  }
  return h;
}

void seal() { s_p.check = checksum(); }

void resetDay() {
  memset(&s_p.day, 0, sizeof(s_p.day));
  s_p.day.lowest_ft = -1;
  s_p.day.closest_km = -1.0f;
  memset(s_p.seen, 0, sizeof(s_p.seen));
}

void resetAll() {
  memset(&s_p, 0, sizeof(s_p));
  s_p.magic = kPersistMagic;
  s_p.day_of_year = -1;
  resetDay();
  seal();
}

/** Returns true if this address is new today. */
bool markSeen(const char* hex) {
  const uint32_t addr = static_cast<uint32_t>(strtoul(hex, nullptr, 16));
  const uint32_t mixed = addr * 2654435761U;
  uint16_t key = static_cast<uint16_t>(mixed >> 16);
  if (key == 0) key = 1;
  size_t i = mixed % kSeenSlots;
  for (size_t probes = 0; probes < kSeenSlots; ++probes) {
    if (s_seen[i] == key) return false;
    if (s_seen[i] == 0) {
      s_seen[i] = key;
      return true;
    }
    i = (i + 1) % kSeenSlots;
  }
  return false;  // table full: stop counting rather than overflow
}

void copyCs(char* out, const char* in) {
  strncpy(out, in, 8);
  out[8] = '\0';
}

float distanceKm(float lat, float lon) {
  const float clat = static_cast<float>(location::lat());
  const float clon = static_cast<float>(location::lon());
  const float dn = (lat - clat) * 111.0f;
  const float de = (lon - clon) * 111.0f * cosf(clat * 0.01745329f);
  return sqrtf(dn * dn + de * de);
}

LogEntry* findLog(const char* hex) {
  for (size_t k = 0; k < s_p.log_count; ++k) {
    const size_t idx = (s_p.log_head + kLogSize - 1 - k) % kLogSize;
    if (strncmp(s_log[idx].hex, hex, 7) == 0) return &s_log[idx];
  }
  return nullptr;
}

void logAircraft(const adsb::Aircraft& p, float dist_km, unsigned long now) {
  LogEntry* e = findLog(p.hex);
  if (e != nullptr && now - e->last_seen_ms > kLogRevisitMs) {
    e = nullptr;  // came back later: new row
  }
  if (e == nullptr) {
    e = &s_log[s_p.log_head];
    s_p.log_head = static_cast<uint16_t>((s_p.log_head + 1) % kLogSize);
    if (s_p.log_count < kLogSize) ++s_p.log_count;
    memset(e, 0, sizeof(*e));
    strncpy(e->hex, p.hex, 6);
    const time_t t = time(nullptr);
    e->first_seen = t > 1700000000 ? t : 0;
    e->closest_km = dist_km;
    e->alt_at_closest_ft = p.alt_known ? p.alt_ft : INT32_MIN;
  }
  copyCs(e->callsign, p.callsign);
  strncpy(e->type, p.type, 4);
  e->type[4] = '\0';
  if (e->route[0] == '\0' && p.has_flight) {
    routes::cachedRoute(p.callsign, e->route, sizeof(e->route));
  }
  e->military = p.military;
  e->watched = p.watched;
  e->last_seen_ms = now;
  if (dist_km < e->closest_km) {
    e->closest_km = dist_km;
    e->alt_at_closest_ft = p.alt_known ? p.alt_ft : INT32_MIN;
  }
}

}  // namespace

void init() {
  if (s_mutex == nullptr) s_mutex = xSemaphoreCreateMutex();
  const esp_reset_reason_t why = esp_reset_reason();
  const bool soft = why == ESP_RST_SW || why == ESP_RST_PANIC ||
                    why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT ||
                    why == ESP_RST_WDT;
  if (soft && s_p.magic == kPersistMagic && s_p.check == checksum() &&
      s_p.log_head < kLogSize && s_p.log_count <= kLogSize) {
    // millis() starts again from zero, so the old timestamps mean nothing.
    for (size_t k = 0; k < s_p.log_count; ++k) s_log[k].last_seen_ms = 0;
    seal();
    Serial.printf("stats: kept today's count (%u planes) and %u log rows\n",
                  static_cast<unsigned>(s_p.day.planes),
                  static_cast<unsigned>(s_p.log_count));
  } else {
    resetAll();
  }
}

void resetForNewPlace() {
  if (s_mutex == nullptr) return;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  resetAll();
  xSemaphoreGive(s_mutex);
}

void update() {
  adsb::Aircraft* planes = adsb::fetchScratch();
  const size_t n = adsb::snapshotAircraft(planes, adsb::kMaxAircraft, nullptr);
  const unsigned long now = millis();

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  struct tm t;
  if (clock::localTime(&t) && t.tm_yday != s_p.day_of_year) {
    if (s_p.day_of_year >= 0) resetDay();  // midnight: start a new day
    s_p.day_of_year = t.tm_yday;
  }

  for (size_t i = 0; i < n; ++i) {
    const adsb::Aircraft& p = planes[i];
    if (p.hex[0] == '\0') continue;
    const float d = distanceKm(p.lat, p.lon);
    if (markSeen(p.hex)) {
      if (s_day.planes < UINT16_MAX) ++s_day.planes;
      if (p.military && s_day.military < UINT16_MAX) ++s_day.military;
    }
    if (p.alt_known && p.alt_ft > s_day.highest_ft) {
      s_day.highest_ft = p.alt_ft;
      copyCs(s_day.highest_cs, p.callsign);
    }
    if (p.alt_known && p.alt_ft > 0 &&
        (s_day.lowest_ft < 0 || p.alt_ft < s_day.lowest_ft)) {
      s_day.lowest_ft = p.alt_ft;
      copyCs(s_day.lowest_cs, p.callsign);
    }
    const int16_t kt = static_cast<int16_t>(lroundf(p.gs_knots));
    if (kt > s_day.fastest_kt && kt < 1500) {
      s_day.fastest_kt = kt;
      copyCs(s_day.fastest_cs, p.callsign);
    }
    if (s_day.closest_km < 0.0f || d < s_day.closest_km) {
      s_day.closest_km = d;
      copyCs(s_day.closest_cs, p.callsign);
    }
    logAircraft(p, d, now);
  }
  seal();
  xSemaphoreGive(s_mutex);
}

DayStats today() {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const DayStats copy = s_day;
  xSemaphoreGive(s_mutex);
  return copy;
}

size_t copyLog(LogEntry* out, size_t max_out) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const size_t n = s_p.log_count < max_out ? s_p.log_count : max_out;
  for (size_t k = 0; k < n; ++k) {
    out[k] = s_log[(s_p.log_head + kLogSize - 1 - k) % kLogSize];
  }
  xSemaphoreGive(s_mutex);
  return n;
}

}  // namespace services::stats
