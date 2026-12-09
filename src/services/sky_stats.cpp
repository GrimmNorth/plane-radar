#include "services/sky_stats.h"

#include <Arduino.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <climits>
#include <cmath>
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
/** Open-addressing set of ICAO addresses seen today. */
constexpr size_t kSeenSlots = 1024;

SemaphoreHandle_t s_mutex = nullptr;
DayStats s_day = {};
uint32_t s_seen[kSeenSlots] = {};  // 0 = empty; stores address + 1
int s_day_of_year = -1;

LogEntry s_log[kLogSize] = {};
size_t s_log_head = 0;  // next write
size_t s_log_count = 0;

void resetDay() {
  memset(&s_day, 0, sizeof(s_day));
  s_day.lowest_ft = -1;
  s_day.closest_km = -1.0f;
  memset(s_seen, 0, sizeof(s_seen));
}

/** Returns true if this address is new today. */
bool markSeen(const char* hex) {
  const uint32_t key = static_cast<uint32_t>(strtoul(hex, nullptr, 16)) + 1U;
  size_t i = (key * 2654435761U) % kSeenSlots;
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
  for (size_t k = 0; k < s_log_count; ++k) {
    const size_t idx = (s_log_head + kLogSize - 1 - k) % kLogSize;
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
    e = &s_log[s_log_head];
    s_log_head = (s_log_head + 1) % kLogSize;
    if (s_log_count < kLogSize) ++s_log_count;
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
  e->watched = ui::radar::watchlistMatches(p.type, p.callsign, p.reg, p.hex);
  e->last_seen_ms = now;
  if (dist_km < e->closest_km) {
    e->closest_km = dist_km;
    e->alt_at_closest_ft = p.alt_known ? p.alt_ft : INT32_MIN;
  }
}

}  // namespace

void init() {
  if (s_mutex == nullptr) s_mutex = xSemaphoreCreateMutex();
  resetDay();
}

void update() {
  adsb::Aircraft* planes = adsb::fetchScratch();
  const size_t n = adsb::snapshotAircraft(planes, adsb::kMaxAircraft, nullptr);
  const unsigned long now = millis();

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  struct tm t;
  if (clock::localTime(&t) && t.tm_yday != s_day_of_year) {
    if (s_day_of_year >= 0) resetDay();  // midnight: start a new day
    s_day_of_year = t.tm_yday;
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
  const size_t n = s_log_count < max_out ? s_log_count : max_out;
  for (size_t k = 0; k < n; ++k) {
    out[k] = s_log[(s_log_head + kLogSize - 1 - k) % kLogSize];
  }
  xSemaphoreGive(s_mutex);
  return n;
}

}  // namespace services::stats
