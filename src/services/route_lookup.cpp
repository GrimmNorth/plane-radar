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

#include "data/large_airports.h"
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
/** Look a known route up again after this long: callsigns get reused for
 *  other flights over the day. */
constexpr unsigned long kRefreshFoundMs = 60UL * 60UL * 1000UL;
/** Back off after a network/server error before trying any lookup again. */
constexpr unsigned long kErrorBackoffMs = 60UL * 1000UL;

enum class State : uint8_t { kEmpty, kFound, kUnknown };

struct Entry {
  char callsign[9];
  char route[12];
  State state;
  bool has_ends;
  float ends[4];  // from_lat, from_lon, to_lat, to_lon (valid when has_ends)
  unsigned long looked_up_ms;
  unsigned long last_used_ms;
};

Entry s_cache[kCacheSize] = {};
SemaphoreHandle_t s_mutex = nullptr;
unsigned long s_backoff_until_ms = 0;

// Plane info card: a few full records, fetched only for the plane picked.
struct DetailEntry {
  char callsign[9];
  Details d;
  DetailState state;  // kFound or kNotFound once looked up; kNone = free
  unsigned long looked_up_ms;
};
constexpr size_t kDetailCacheSize = 16;
DetailEntry s_details[kDetailCacheSize] = {};
unsigned long s_wanted_retry_ms = 0;  // card lookup: not before this time
char s_wanted_failed[9] = "";         // callsign that last failed
uint8_t s_wanted_errors = 0;          // failures in a row for it
char s_wanted[9] = "";  // callsign the card is waiting for ("" = none)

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

void storeResult(const char* callsign, const char* route, bool found,
                 const float* ends = nullptr) {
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
  e.state = found ? State::kFound : State::kUnknown;
  e.has_ends = found && ends != nullptr;
  if (e.has_ends) memcpy(e.ends, ends, sizeof(e.ends));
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
              millis() - e.looked_up_ms >= kRetryUnknownMs) ||
             (e.state == State::kFound &&
              millis() - e.looked_up_ms >= kRefreshFoundMs);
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


/** Position of an airport from its ICAO code, from the built-in table. */
bool icaoPosition(const char* icao, float* lat, float* lon) {
  if (strlen(icao) != 4) return false;
  for (size_t i = 0; i < data::large_airports::kAirportCount; ++i) {
    const data::large_airports::Airport& a = data::large_airports::kAirports[i];
    if (strncmp(a.ident, icao, 4) == 0) {
      *lat = static_cast<float>(a.lat_e7) / 1e7f;
      *lon = static_cast<float>(a.lon_e7) / 1e7f;
      return true;
    }
  }
  return false;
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
    float ends[4];
    bool have_ends = false;
    const char* gt = strchr(route, '>');
    if (gt != nullptr && gt - route == 4) {
      char from[5];
      memcpy(from, route, 4);
      from[4] = '\0';
      have_ends = icaoPosition(from, &ends[0], &ends[1]) &&
                  icaoPosition(gt + 1, &ends[2], &ends[3]);
    }
    storeResult(callsign, route, true, have_ends ? ends : nullptr);
    Serial.printf("route: %s %s (hexdb)\n", callsign, route);
  } else {
    storeResult(callsign, "", false);
  }
  return true;
}

bool fillDetails(JsonObjectConst fr, Details* d);
void storeDetails(const char* callsign, const Details* d);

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
  filter["response"]["flightroute"]["origin"]["latitude"] = true;
  filter["response"]["flightroute"]["origin"]["longitude"] = true;
  filter["response"]["flightroute"]["destination"]["latitude"] = true;
  filter["response"]["flightroute"]["destination"]["longitude"] = true;
  // Also what the plane info card shows, so clicking this plane later needs
  // no second request.
  filter["response"]["flightroute"]["airline"]["name"] = true;
  filter["response"]["flightroute"]["airline"]["icao"] = true;
  for (const char* end : {"origin", "destination"}) {
    filter["response"]["flightroute"][end]["municipality"] = true;
    filter["response"]["flightroute"][end]["country_iso_name"] = true;
  }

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
  float ends[4];
  JsonObjectConst o = fr["origin"].as<JsonObjectConst>();
  JsonObjectConst t = fr["destination"].as<JsonObjectConst>();
  const bool have_ends =
      o["latitude"].is<float>() && o["longitude"].is<float>() &&
      t["latitude"].is<float>() && t["longitude"].is<float>();
  if (have_ends) {
    ends[0] = o["latitude"].as<float>();
    ends[1] = o["longitude"].as<float>();
    ends[2] = t["latitude"].as<float>();
    ends[3] = t["longitude"].as<float>();
  }
  storeResult(callsign, route, true, have_ends ? ends : nullptr);
  Details det;
  memset(&det, 0, sizeof(det));
  if (fillDetails(fr, &det)) {
    if (!det.has_coords) {
      det.has_coords = icaoPosition(det.from_code, &det.from_lat, &det.from_lon) &&
                       icaoPosition(det.to_code, &det.to_lat, &det.to_lon);
    }
    storeDetails(callsign, &det);
  }
  Serial.printf("route: %s %s\n", callsign, route);
  return true;
}


/**
 * Copy UTF-8 `src` as plain ASCII for the screen font: accented Latin letters
 * lose their accents ("Líneas" -> "Lineas"), anything else is dropped.
 */
void copyAscii(char* dst, size_t len, const char* src) {
  // Latin-1 Supplement 0xC0-0xFF folded to a base letter ('\0' = drop).
  static const char kFold[] =
      "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs"   // 0xC0-0xDF
      "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";  // 0xE0-0xFF
  size_t o = 0;
  const unsigned char* p = reinterpret_cast<const unsigned char*>(src);
  while (*p != 0 && o + 1 < len) {
    if (*p < 0x80) {
      dst[o++] = static_cast<char>(*p++);
    } else if (*p == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
      dst[o++] = kFold[p[1] - 0x80];  // U+00C0..U+00FF
      p += 2;
    } else {
      ++p;  // skip a multi-byte character we can't show
      while ((*p & 0xC0) == 0x80) ++p;
    }
  }
  dst[o] = '\0';
}

int findDetailLocked(const char* callsign) {
  for (size_t i = 0; i < kDetailCacheSize; ++i) {
    if (s_details[i].state != DetailState::kNone &&
        strncmp(s_details[i].callsign, callsign, sizeof(s_details[i].callsign)) == 0) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void storeDetails(const char* callsign, const Details* d) {
  lock();
  int idx = findDetailLocked(callsign);
  if (idx < 0) {
    idx = 0;
    for (size_t i = 0; i < kDetailCacheSize; ++i) {
      if (s_details[i].state == DetailState::kNone) { idx = static_cast<int>(i); break; }
      if (s_details[i].looked_up_ms < s_details[idx].looked_up_ms) idx = static_cast<int>(i);
    }
  }
  DetailEntry& e = s_details[idx];
  strncpy(e.callsign, callsign, sizeof(e.callsign) - 1);
  e.callsign[sizeof(e.callsign) - 1] = '\0';
  if (d != nullptr) {
    e.d = *d;
    e.state = DetailState::kFound;
  } else {
    memset(&e.d, 0, sizeof(e.d));
    e.state = DetailState::kNotFound;
  }
  e.looked_up_ms = millis();
  unlock();
}

/** Fills `d` from an adsbdb "flightroute" object. True when it has both
 *  airport codes. Shared by the card lookup and the background route lookup. */
bool fillDetails(JsonObjectConst fr, Details* d) {
  bool have_route = false;
  copyAscii(d->airline, sizeof(d->airline), fr["airline"]["name"] | "");
  copyAscii(d->airline_code, sizeof(d->airline_code),
            fr["airline"]["icao"] | "");
  pickCode(fr["origin"].as<JsonObjectConst>(), d->from_code,
           sizeof(d->from_code));
  pickCode(fr["destination"].as<JsonObjectConst>(), d->to_code,
           sizeof(d->to_code));
  copyAscii(d->from_city, sizeof(d->from_city),
            fr["origin"]["municipality"] | "");
  copyAscii(d->to_city, sizeof(d->to_city),
            fr["destination"]["municipality"] | "");
  copyAscii(d->from_country, sizeof(d->from_country),
            fr["origin"]["country_iso_name"] | "");
  copyAscii(d->to_country, sizeof(d->to_country),
            fr["destination"]["country_iso_name"] | "");
  have_route = d->from_code[0] != '\0' && d->to_code[0] != '\0';
  JsonObjectConst o = fr["origin"].as<JsonObjectConst>();
  JsonObjectConst t = fr["destination"].as<JsonObjectConst>();
  if (o["latitude"].is<float>() && o["longitude"].is<float>() &&
      t["latitude"].is<float>() && t["longitude"].is<float>()) {
    d->from_lat = o["latitude"].as<float>();
    d->from_lon = o["longitude"].as<float>();
    d->to_lat = t["latitude"].as<float>();
    d->to_lon = t["longitude"].as<float>();
    d->has_coords = true;
  }
  return have_route;
}

/** Full adsbdb record (airline, cities), hexdb codes as a fallback. */
Lookup fetchDetails(const char* callsign, Details* d) {
  memset(d, 0, sizeof(*d));
  String url = kApiBase;
  url += callsign;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, url)) return Lookup::kError;
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  const int code = http.GET();
  if (code != HTTP_CODE_OK && code != HTTP_CODE_NOT_FOUND) {
    Serial.printf("details: %s HTTP %d\n", callsign, code);
    http.end();
    return Lookup::kError;
  }
  bool have_route = false;
  if (code == HTTP_CODE_OK) {
    JsonDocument filter;
    JsonObject f = filter["response"]["flightroute"].to<JsonObject>();
    f["airline"]["name"] = true;
    f["airline"]["icao"] = true;
    for (const char* end : {"origin", "destination"}) {
      f[end]["iata_code"] = true;
      f[end]["icao_code"] = true;
      f[end]["municipality"] = true;
      f[end]["country_iso_name"] = true;
      f[end]["latitude"] = true;
      f[end]["longitude"] = true;
    }
    JsonDocument doc;
    const DeserializationError err = deserializeJson(
        doc, http.getString(), DeserializationOption::Filter(filter));
    http.end();
    if (err) return Lookup::kError;
    JsonObjectConst fr = doc["response"]["flightroute"].as<JsonObjectConst>();
    if (!fr.isNull()) {
      have_route = fillDetails(fr, d);
    }
  } else {
    http.end();
  }
  if (!have_route) {
    // Codes only from hexdb ("AMS>LHR" style comes back as ICAO codes).
    char route[12];
    if (fetchHexdb(callsign, route, sizeof(route)) == Lookup::kFound) {
      const char* gt = strchr(route, '>');
      if (gt != nullptr) {
        snprintf(d->from_code, sizeof(d->from_code), "%.*s",
                 static_cast<int>(gt - route), route);
        snprintf(d->to_code, sizeof(d->to_code), "%s", gt + 1);
        have_route = true;
      }
    }
  }
  // No positions from adsbdb (or only ICAO codes from hexdb): try the
  // built-in airport table.
  if (have_route && !d->has_coords) {
    d->has_coords = icaoPosition(d->from_code, &d->from_lat, &d->from_lon) &&
                    icaoPosition(d->to_code, &d->to_lat, &d->to_lon);
  }
  if (!have_route && d->airline[0] == '\0') return Lookup::kNotFound;
  if (have_route) {
    char route[12];
    snprintf(route, sizeof(route), "%s>%s", d->from_code, d->to_code);
    const float ends[4] = {d->from_lat, d->from_lon, d->to_lat, d->to_lon};
    storeResult(callsign, route, true, d->has_coords ? ends : nullptr);  // tags can show it too
  }
  return Lookup::kFound;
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

bool cachedRouteEnds(const char* callsign, float out[4]) {
  if (callsign == nullptr || callsign[0] == '\0') return false;
  lock();
  const int idx = findLocked(callsign);
  const bool ok = idx >= 0 && s_cache[idx].state == State::kFound &&
                  s_cache[idx].has_ends;
  if (ok) memcpy(out, s_cache[idx].ends, sizeof(s_cache[idx].ends));
  unlock();
  return ok;
}

void lookupMissing(size_t max_lookups) {
  if (WiFi.status() != WL_CONNECTED) return;
  if (ESP.getMaxAllocHeap() < 30000) return;  // keep memory for the radar feed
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

DetailState details(const char* callsign, Details* out) {
  if (callsign == nullptr || callsign[0] == '\0') return DetailState::kNone;
  lock();
  const int idx = findDetailLocked(callsign);
  DetailState st = DetailState::kPending;
  if (idx >= 0 && !(s_details[idx].state == DetailState::kNotFound &&
                    millis() - s_details[idx].looked_up_ms >= kRetryUnknownMs)) {
    st = s_details[idx].state;
    if (st == DetailState::kFound && out != nullptr) *out = s_details[idx].d;
    if (st == DetailState::kFound &&
        millis() - s_details[idx].looked_up_ms >= kRefreshFoundMs) {
      // Keep showing it, but fetch it again in the background.
      strncpy(s_wanted, callsign, sizeof(s_wanted) - 1);
      s_wanted[sizeof(s_wanted) - 1] = '\0';
    }
  } else {
    strncpy(s_wanted, callsign, sizeof(s_wanted) - 1);
    s_wanted[sizeof(s_wanted) - 1] = '\0';
  }
  unlock();
  return st;
}

void lookupWanted() {
  char cs[9];
  lock();
  strncpy(cs, s_wanted, sizeof(cs));
  const int known = cs[0] != '\0' ? findDetailLocked(cs) : -1;
  if (known >= 0 && s_details[known].state == DetailState::kFound &&
      millis() - s_details[known].looked_up_ms < kRefreshFoundMs) {
    // The background route lookup already fetched everything the card needs.
    s_wanted[0] = '\0';
    cs[0] = '\0';
  }
  unlock();
  if (cs[0] == '\0') return;
  if (WiFi.status() != WL_CONNECTED) return;
  if (ESP.getMaxAllocHeap() < 30000) return;  // try again shortly
  // Someone is waiting on this one, so a failed background lookup's long
  // backoff doesn't apply; only our own short retry delay does.
  if (s_wanted_retry_ms != 0 &&
      static_cast<long>(millis() - s_wanted_retry_ms) < 0) {
    return;
  }
  s_wanted_retry_ms = 0;

  Details d;
  const Lookup r = fetchDetails(cs, &d);
  if (r == Lookup::kError) {
    // Usually a passing memory shortage: try again in a couple of seconds,
    // and only after a few failures in a row wait longer.
    if (strncmp(s_wanted_failed, cs, sizeof(s_wanted_failed)) != 0) {
      strncpy(s_wanted_failed, cs, sizeof(s_wanted_failed) - 1);
      s_wanted_failed[sizeof(s_wanted_failed) - 1] = '\0';
      s_wanted_errors = 0;
    }
    ++s_wanted_errors;
    s_wanted_retry_ms =
        millis() + (s_wanted_errors >= 3 ? 10000UL : 2000UL);
    if (s_wanted_retry_ms == 0) s_wanted_retry_ms = 1;
    return;
  }
  s_wanted_errors = 0;
  storeDetails(cs, r == Lookup::kFound ? &d : nullptr);
  Serial.printf("details: %s %s\n", cs, r == Lookup::kFound ? "found" : "unknown");
  lock();
  if (strncmp(s_wanted, cs, sizeof(cs)) == 0) s_wanted[0] = '\0';
  unlock();
}

}  // namespace services::routes
