#include "services/route_lookup.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <ArduinoJson.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cctype>
#include <cmath>
#include <cstring>

#include "services/adsb_client.h"
#include "services/radar_location.h"

namespace services::routes {

namespace {

constexpr char kApiBase[] = "https://api.adsbdb.com/v0/callsign/";
/** Fallback when adsbdb doesn't know a callsign; answers with ICAO codes. */
constexpr char kHexdbBase[] = "https://hexdb.io/api/v1/route/icao/";
constexpr int kTimeoutMs = 5000;
constexpr size_t kCacheSize = 48;
/** Retry an unknown/failed callsign after this long. */
constexpr unsigned long kRetryUnknownMs = 30UL * 60UL * 1000UL;
/** Back off after a network/server error before trying any lookup again. */
constexpr unsigned long kErrorBackoffMs = 60UL * 1000UL;

enum class State : uint8_t { kEmpty, kFound, kUnknown };

struct Entry {
  char callsign[9];
  char route[12];
  char airline[24];
  char from_city[18];
  char to_city[18];
  State state;
  unsigned long looked_up_ms;
  unsigned long last_used_ms;
};

Entry s_cache[kCacheSize] = {};
SemaphoreHandle_t s_mutex = nullptr;
unsigned long s_backoff_until_ms = 0;

void lock() {
  if (s_mutex != nullptr) xSemaphoreTake(s_mutex, portMAX_DELAY);
}
void unlock() {
  if (s_mutex != nullptr) xSemaphoreGive(s_mutex);
}

/** Index of callsign in cache, or -1. Caller holds the lock. */
int findLocked(const char* callsign) {
  for (size_t i = 0; i < kCacheSize; ++i) {
    if (s_cache[i].state != State::kEmpty &&
        strncmp(s_cache[i].callsign, callsign, sizeof(s_cache[i].callsign)) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

/** Free slot, or the least recently used one. Caller holds the lock. */
size_t slotForInsertLocked() {
  size_t oldest = 0;
  for (size_t i = 0; i < kCacheSize; ++i) {
    if (s_cache[i].state == State::kEmpty) return i;
    if (s_cache[i].last_used_ms < s_cache[oldest].last_used_ms) oldest = i;
  }
  return oldest;
}

void copyTrunc(char* out, size_t len, const char* in) {
  strncpy(out, in != nullptr ? in : "", len - 1);
  out[len - 1] = '\0';
}

void storeResult(const char* callsign, const char* route, bool found,
                 const char* airline = "", const char* from_city = "",
                 const char* to_city = "") {
  lock();
  int idx = findLocked(callsign);
  if (idx < 0) idx = static_cast<int>(slotForInsertLocked());
  Entry& e = s_cache[idx];
  strncpy(e.callsign, callsign, sizeof(e.callsign) - 1);
  e.callsign[sizeof(e.callsign) - 1] = '\0';
  if (found) {
    strncpy(e.route, route, sizeof(e.route) - 1);
    e.route[sizeof(e.route) - 1] = '\0';
  } else {
    e.route[0] = '\0';
  }
  copyTrunc(e.airline, sizeof(e.airline), found ? airline : "");
  copyTrunc(e.from_city, sizeof(e.from_city), found ? from_city : "");
  copyTrunc(e.to_city, sizeof(e.to_city), found ? to_city : "");
  e.state = found ? State::kFound : State::kUnknown;
  e.looked_up_ms = millis();
  e.last_used_ms = millis();
  unlock();
}

/** Airline-style callsign: 3 letters then a digit (e.g. BAW123, EZY45AB). */
bool looksLikeAirlineFlight(const char* cs) {
  if (strlen(cs) < 4) return false;
  for (int i = 0; i < 3; ++i) {
    if (!isalpha(static_cast<unsigned char>(cs[i]))) return false;
  }
  return isdigit(static_cast<unsigned char>(cs[3])) != 0;
}

bool needsLookup(const char* callsign) {
  lock();
  const int idx = findLocked(callsign);
  bool needed = true;
  if (idx >= 0) {
    const Entry& e = s_cache[idx];
    needed = (e.state == State::kUnknown &&
              millis() - e.looked_up_ms >= kRetryUnknownMs);
  }
  unlock();
  return needed;
}

void pickCode(JsonObjectConst airport, char* out, size_t out_len) {
  out[0] = '\0';
  const char* code = airport["iata_code"] | "";
  if (code[0] == '\0') code = airport["icao_code"] | "";
  strncpy(out, code, out_len - 1);
  out[out_len - 1] = '\0';
}

enum class Lookup : uint8_t { kFound, kNotFound, kError };

/**
 * hexdb.io: {"flight":"BAW1","route":"EGLL-KJFK",...}. Multi-leg routes
 * ("EGLL-LIRF-EGLL") show the first and last airport.
 */
Lookup fetchHexdb(const char* callsign, char* route, size_t route_len) {
  String url = kHexdbBase;
  url += callsign;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, url)) {
    return Lookup::kError;
  }
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  const int code = http.GET();
  if (code == HTTP_CODE_NOT_FOUND) {
    http.end();
    return Lookup::kNotFound;
  }
  if (code != HTTP_CODE_OK) {
    http.end();
    return Lookup::kError;
  }
  JsonDocument filter;
  filter["route"] = true;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(
      doc, http.getString(), DeserializationOption::Filter(filter));
  http.end();
  if (err) {
    return Lookup::kNotFound;  // hexdb answers "n/a" text for unknowns
  }
  const char* r = doc["route"] | "";
  const char* dash = strchr(r, '-');
  const char* last = strrchr(r, '-');
  if (dash == nullptr || dash - r > 4 || strlen(last + 1) == 0 ||
      strlen(last + 1) > 4) {
    return Lookup::kNotFound;
  }
  snprintf(route, route_len, "%.*s>%s", static_cast<int>(dash - r), r,
           last + 1);
  return Lookup::kFound;
}

/** adsbdb had nothing: ask hexdb. A hexdb outage just records "unknown". */
bool tryFallback(const char* callsign) {
  char route[12];
  if (fetchHexdb(callsign, route, sizeof(route)) == Lookup::kFound) {
    storeResult(callsign, route, true);
    Serial.printf("route: %s %s (hexdb)\n", callsign, route);
  } else {
    storeResult(callsign, "", false);
  }
  return true;
}

/** Returns true if the server answered (found or not); false on errors. */
bool fetchRoute(const char* callsign) {
  String url = kApiBase;
  url += callsign;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, url)) {
    return false;
  }
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  const int code = http.GET();

  if (code == HTTP_CODE_NOT_FOUND) {
    http.end();
    return tryFallback(callsign);
  }
  if (code != HTTP_CODE_OK) {
    Serial.printf("route: %s HTTP %d\n", callsign, code);
    http.end();
    return false;
  }

  JsonDocument filter;
  filter["response"]["flightroute"]["origin"]["iata_code"] = true;
  filter["response"]["flightroute"]["origin"]["icao_code"] = true;
  filter["response"]["flightroute"]["destination"]["iata_code"] = true;
  filter["response"]["flightroute"]["destination"]["icao_code"] = true;
  filter["response"]["flightroute"]["origin"]["municipality"] = true;
  filter["response"]["flightroute"]["destination"]["municipality"] = true;
  filter["response"]["flightroute"]["airline"]["name"] = true;

  JsonDocument doc;
  const DeserializationError err = deserializeJson(
      doc, http.getString(), DeserializationOption::Filter(filter));
  http.end();
  if (err) {
    Serial.printf("route: %s JSON %s\n", callsign, err.c_str());
    return false;
  }

  JsonObjectConst fr = doc["response"]["flightroute"].as<JsonObjectConst>();
  if (fr.isNull()) {
    return tryFallback(callsign);
  }
  char from[5];
  char to[5];
  pickCode(fr["origin"].as<JsonObjectConst>(), from, sizeof(from));
  pickCode(fr["destination"].as<JsonObjectConst>(), to, sizeof(to));
  if (from[0] == '\0' || to[0] == '\0') {
    return tryFallback(callsign);
  }
  char route[12];
  snprintf(route, sizeof(route), "%s>%s", from, to);
  storeResult(callsign, route, true, fr["airline"]["name"] | "",
              fr["origin"]["municipality"] | "",
              fr["destination"]["municipality"] | "");
  Serial.printf("route: %s %s\n", callsign, route);
  return true;
}

}  // namespace

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

bool cachedRoute(const char* callsign, char* out, size_t out_len) {
  if (out_len == 0) return false;
  out[0] = '\0';
  if (callsign == nullptr || callsign[0] == '\0') return false;
  lock();
  const int idx = findLocked(callsign);
  bool found = false;
  if (idx >= 0 && s_cache[idx].state == State::kFound) {
    strncpy(out, s_cache[idx].route, out_len - 1);
    out[out_len - 1] = '\0';
    s_cache[idx].last_used_ms = millis();
    found = true;
  }
  unlock();
  return found;
}

bool cachedDetails(const char* callsign, RouteDetails* out) {
  memset(out, 0, sizeof(*out));
  if (callsign == nullptr || callsign[0] == '\0') return false;
  lock();
  const int idx = findLocked(callsign);
  const bool found = idx >= 0 && s_cache[idx].state == State::kFound;
  if (found) {
    const Entry& e = s_cache[idx];
    copyTrunc(out->route, sizeof(out->route), e.route);
    copyTrunc(out->airline, sizeof(out->airline), e.airline);
    copyTrunc(out->from_city, sizeof(out->from_city), e.from_city);
    copyTrunc(out->to_city, sizeof(out->to_city), e.to_city);
  }
  unlock();
  return found;
}

void lookupMissing(size_t max_lookups) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (ESP.getMaxAllocHeap() < 45000) return;  // keep memory for the radar feed
  if (s_backoff_until_ms != 0 &&
      static_cast<long>(millis() - s_backoff_until_ms) < 0) {
    return;
  }
  s_backoff_until_ms = 0;

  adsb::Aircraft* planes = adsb::fetchScratch();
  const size_t n = adsb::snapshotAircraft(planes, adsb::kMaxAircraft, nullptr);

  // Nearest first: those are the tags you are most likely looking at.
  static uint8_t order[adsb::kMaxAircraft];
  static float dist_sq[adsb::kMaxAircraft];
  const float clat = static_cast<float>(location::lat());
  const float clon = static_cast<float>(location::lon());
  const float lon_scale = cosf(clat * 0.01745329f);
  for (size_t i = 0; i < n; ++i) {
    const float dn = planes[i].lat - clat;
    const float de = (planes[i].lon - clon) * lon_scale;
    dist_sq[i] = dn * dn + de * de;
    order[i] = static_cast<uint8_t>(i);
  }
  for (size_t i = 1; i < n; ++i) {
    const uint8_t key = order[i];
    size_t j = i;
    while (j > 0 && dist_sq[order[j - 1]] > dist_sq[key]) {
      order[j] = order[j - 1];
      --j;
    }
    order[j] = key;
  }

  // Keep the radar feed fresh: stop after ~4 s of lookups this cycle.
  const unsigned long started_ms = millis();
  size_t done = 0;
  for (size_t k = 0; k < n && done < max_lookups; ++k) {
    if (millis() - started_ms > 4000UL) break;
    const size_t i = order[k];
    const char* cs = planes[i].callsign;
    if (!planes[i].has_flight || !looksLikeAirlineFlight(cs)) continue;
    if (!needsLookup(cs)) continue;
    ++done;
    if (!fetchRoute(cs)) {
      s_backoff_until_ms = millis() + kErrorBackoffMs;
      return;
    }
  }
}

}  // namespace services::routes
