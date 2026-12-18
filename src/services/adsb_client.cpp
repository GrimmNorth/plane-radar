#include "services/adsb_client.h"

#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <ArduinoJson.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cmath>
#include <cstring>

#include "config.h"
#include "services/http_body_framing.h"
#include "ui/radar_options.h"

namespace services::adsb {

namespace {

// All three serve readsb-style JSON ({"ac":[...]}); only the URL differs.
struct Source {
  const char* name;
  const char* prefix;  // + lat
  const char* mid1;    // + lon
  const char* mid2;    // + radius (nm)
};
constexpr Source kSources[] = {
    {"adsb.fi", "https://opendata.adsb.fi/api/v3/lat/", "/lon/", "/dist/"},
    {"adsb.lol", "https://api.adsb.lol/v2/point/", "/", "/"},
};
constexpr size_t kSourceCount = sizeof(kSources) / sizeof(kSources[0]);
/** After this many failures in a row, try the next source. One is enough: a
 *  failed attempt can take 10 seconds or more, and the screen goes to the
 *  clock if there is no fresh data for too long. */
constexpr int kFailuresBeforeSwitch = 1;
/** Go back to the primary source after this long on a backup (the backup is
 *  often slower, so do not stay on it for long). */
constexpr unsigned long kBackupHoldMs = 2UL * 60UL * 1000UL;

size_t s_source = 0;
int s_failures = 0;
unsigned long s_on_backup_since_ms = 0;
const char* s_active_name = "adsb.fi";
constexpr float kKmPerNm = 1.852f;
constexpr int kConnectTimeoutMs = 5000;  // TLS handshake needs room
constexpr unsigned long kRequestTimeoutMs = 6000;
/** Reading the body: give up after this long with no data arriving... */
constexpr unsigned long kBodyIdleMs = 6000;
/** ...but a big response (a busy airport can be 200+ planes) is allowed this
 *  long in total while data keeps flowing. */
constexpr unsigned long kBodyTotalMs = 20000;

Aircraft s_aircraft[kMaxAircraft];
size_t s_aircraft_count = 0;
unsigned long s_last_update_ms = 0;
PollFn s_poll_fn = nullptr;
SemaphoreHandle_t s_mutex = nullptr;

/** Publish parsed aircraft to the shared buffer atomically. */
void formatAltitudeImpl(const Aircraft& a, char* out, size_t len) {
  if (len == 0) return;
  if (a.on_ground) {
    snprintf(out, len, "GND");
  } else if (a.alt_known) {
    snprintf(out, len, "%ld ft", static_cast<long>(a.alt_ft));
  } else {
    out[0] = '\0';
  }
}

void publish(const Aircraft* src, size_t count) {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  for (size_t i = 0; i < count; ++i) {
    s_aircraft[i] = src[i];
  }
  s_aircraft_count = count;
  s_last_update_ms = millis();  // base time for dead-reckoning
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
}

// Turn rate per plane, from how its track changed since the last fetch (the
// previous list is still in s_aircraft). Only this task writes that list, so
// no lock is needed to read it here. A plane gets 0 (straight) unless it is
// fast enough, was seen last time, and the change is a believable turn:
// 3 deg/s is a standard-rate turn for an airliner, so more than 6 is noise.
void estimateTurnRates(Aircraft* planes, size_t n) {
  const unsigned long now_ms = millis();
  for (size_t i = 0; i < n; ++i) {
    Aircraft& a = planes[i];
    a.turn_q = 0;
    if (s_last_update_ms == 0 || a.on_ground || a.gs_knots < 40.0f) continue;
    for (size_t k = 0; k < s_aircraft_count; ++k) {
      const Aircraft& old = s_aircraft[k];
      if (strncmp(old.hex, a.hex, sizeof(a.hex)) != 0) continue;
      // Time between the two position fixes themselves.
      const long dt_ms =
          static_cast<long>(now_ms - s_last_update_ms) +
          (static_cast<long>(old.pos_age_ms) - static_cast<long>(a.pos_age_ms));
      if (dt_ms < 2000 || dt_ms > 12000 || old.on_ground) break;
      float delta = fmodf(a.track_deg - old.track_deg + 540.0f, 360.0f) - 180.0f;
      float rate = delta / (static_cast<float>(dt_ms) / 1000.0f);
      if (fabsf(rate) > 6.0f) break;
      if (old.turn_q != 0) {
        // Blend with the last estimate so one noisy reading doesn't swing it.
        rate = 0.7f * rate + 0.3f * static_cast<float>(old.turn_q) * kTurnStepDps;
      }
      if (fabsf(rate) < 0.4f) break;  // straight, or too small to matter
      a.turn_q = static_cast<int8_t>(lroundf(rate / kTurnStepDps));
      break;
    }
  }
}

void pollNetwork() {
  if (s_poll_fn != nullptr) {
    s_poll_fn();
  }
}

int performGetWithPoll(HTTPClient& http) {
  http.setConnectTimeout(kConnectTimeoutMs);
  const unsigned long deadline = millis() + kRequestTimeoutMs;
  // A failed TLS connect (e.g. no memory) also reports "refused"; retrying
  // in a tight loop just churns the heap, so try a few times, spaced out.
  for (int attempt = 0; attempt < 3 && static_cast<long>(millis() - deadline) < 0;
       ++attempt) {
    pollNetwork();
    const int code = http.GET();
    if (code > 0) {
      return code;
    }
    if (code != HTTPC_ERROR_CONNECTION_REFUSED &&
        code != HTTPC_ERROR_NOT_CONNECTED) {
      return code;
    }
    delay(300);
  }
  return HTTPC_ERROR_READ_TIMEOUT;
}

/**
 * Pumps the socket one byte at a time, in blocks, without buffering the whole
 * response.
 *
 * Each refill runs the network poll callback, which is why HTTPClient's own
 * body readers (getString/writeToStream) can't be used here -- they block
 * without giving the fetch task a chance to poll. That also means they can't
 * de-chunk for us, so the wire image comes out raw and BodyFramer unwraps it.
 *
 * Where the body ends is BodyFramer's business, not this class's: it stops
 * pulling at the right byte. Reading a little past that point into buffer_ is
 * harmless while the connection is torn down after every fetch.
 */
class PollingSocketSource {
 public:
  PollingSocketSource(HTTPClient& http, WiFiClient& stream,
                      unsigned long idle_ms, unsigned long total_ms)
      : http_(&http),
        stream_(&stream),
        idle_ms_(idle_ms),
        deadline_(millis() + total_ms),
        idle_deadline_(millis() + idle_ms) {}

  /** Next raw byte, or -1 once the socket closes or the deadline passes. */
  int read() {
    if (pos_ >= len_ && !refill()) {
      return -1;
    }
    return static_cast<unsigned char>(buffer_[pos_++]);
  }

 private:
  bool refill() {
    pos_ = 0;
    len_ = 0;
    while (static_cast<long>(millis() - deadline_) < 0 &&
           static_cast<long>(millis() - idle_deadline_) < 0) {
      pollNetwork();
      const int available = stream_->available();
      if (available > 0) {
        const int to_read = available > static_cast<int>(sizeof(buffer_))
                                ? static_cast<int>(sizeof(buffer_))
                                : available;
        const int read_bytes = stream_->readBytes(buffer_, to_read);
        if (read_bytes > 0) {
          len_ = static_cast<size_t>(read_bytes);
          idle_deadline_ = millis() + idle_ms_;
          return true;
        }
      }
      if (!http_->connected() && stream_->available() <= 0) {
        break;  // server closed and the socket is drained
      }
      delay(1);
    }
    return false;
  }

  HTTPClient* http_;
  WiFiClient* stream_;
  unsigned long idle_ms_;
  unsigned long deadline_;
  unsigned long idle_deadline_;
  char buffer_[512];
  size_t pos_ = 0;
  size_t len_ = 0;
};

using BodyReader = services::http::BodyFramer<PollingSocketSource>;

float kmToNauticalMiles(float km) { return km / kKmPerNm; }

bool readJsonFloat(const JsonObject& obj, const char* key, float* out) {
  if (obj[key].is<float>() || obj[key].is<double>() || obj[key].is<int>()) {
    *out = obj[key].as<float>();
    return true;
  }
  return false;
}

float pickNoseHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickTrackHeading(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "track", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "true_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "mag_heading", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "dir", &v)) {
    return v;
  }
  return 0.0f;
}

float pickGroundSpeed(const JsonObject& plane) {
  float v = 0.0f;
  if (readJsonFloat(plane, "gs", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "tas", &v)) {
    return v;
  }
  if (readJsonFloat(plane, "ias", &v)) {
    return v;
  }
  return 0.0f;
}

bool isOnGround(const JsonObject& plane) {
  if (!plane["alt_baro"].is<const char*>()) {
    return false;
  }
  return strcmp(plane["alt_baro"].as<const char*>(), "ground") == 0;
}

void copyJsonStringTrimmed(const JsonObject& obj, const char* key, char* out,
                           size_t out_len) {
  out[0] = '\0';
  if (out_len == 0 || !obj[key].is<const char*>()) {
    return;
  }
  const char* s = obj[key].as<const char*>();
  size_t n = strnlen(s, out_len - 1);
  while (n > 0 && s[n - 1] == ' ') {
    --n;
  }
  memcpy(out, s, n);
  out[n] = '\0';
}

/** Altitude in feet if known (baro, else geometric). */
bool altitudeFt(const JsonObject& plane, float* out) {
  return readJsonFloat(plane, "alt_baro", out) ||
         readJsonFloat(plane, "alt_geom", out);
}

void fillTagFields(Aircraft* ac, const JsonObject& plane) {
  copyJsonStringTrimmed(plane, "hex", ac->hex, sizeof(ac->hex));
  copyJsonStringTrimmed(plane, "flight", ac->callsign, sizeof(ac->callsign));
  ac->has_flight = ac->callsign[0] != '\0';
  ac->military = (plane["dbFlags"] | 0) & 1;
  if (ac->callsign[0] == '\0') {
    copyJsonStringTrimmed(plane, "hex", ac->callsign, sizeof(ac->callsign));
  }

  copyJsonStringTrimmed(plane, "t", ac->type, sizeof(ac->type));

  float alt_ft = 0.0f;
  ac->alt_known = altitudeFt(plane, &alt_ft);
  ac->alt_ft = ac->alt_known ? static_cast<int32_t>(lroundf(alt_ft)) : 0;
  ac->on_ground = isOnGround(plane);
  if (ac->on_ground) {
    ac->alt_known = true;
    ac->alt_ft = 0;
  }

  copyJsonStringTrimmed(plane, "r", ac->reg, sizeof(ac->reg));
  float rate = 0.0f;
  ac->rate_known = readJsonFloat(plane, "baro_rate", &rate) ||
                   readJsonFloat(plane, "geom_rate", &rate);
  if (rate > 32000.0f) rate = 32000.0f;
  if (rate < -32000.0f) rate = -32000.0f;
  ac->baro_rate = static_cast<int16_t>(lroundf(rate));

  copyJsonStringTrimmed(plane, "category", ac->category, sizeof(ac->category));
  copyJsonStringTrimmed(plane, "squawk", ac->squawk, sizeof(ac->squawk));
  const char* emergency = plane["emergency"] | "none";
  ac->emergency = strcmp(ac->squawk, "7500") == 0 ||
                  strcmp(ac->squawk, "7600") == 0 ||
                  strcmp(ac->squawk, "7700") == 0 ||
                  (emergency[0] != '\0' && strcmp(emergency, "none") != 0);
}

}  // namespace

Aircraft* loopScratch() {
  static Aircraft buf[kMaxAircraft];
  return buf;
}

Aircraft* fetchScratch() {
  static Aircraft buf[kMaxAircraft];
  return buf;
}

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

void setPollFn(PollFn fn) { s_poll_fn = fn; }

namespace {
volatile bool s_refresh_requested = false;
}  // namespace

void refreshNow() {
  publish(nullptr, 0);  // the old spot's planes mean nothing at the new one
  s_refresh_requested = true;
}

bool takeRefreshRequest() {
  const bool requested = s_refresh_requested;
  s_refresh_requested = false;
  return requested;
}

size_t aircraftCount() { return s_aircraft_count; }

void visitAircraft(VisitFn fn, void* ctx) {
  if (s_mutex != nullptr) xSemaphoreTake(s_mutex, portMAX_DELAY);
  for (size_t i = 0; i < s_aircraft_count; ++i) fn(s_aircraft[i], ctx);
  if (s_mutex != nullptr) xSemaphoreGive(s_mutex);
}

const Aircraft* aircraftList() { return s_aircraft; }

unsigned long lastUpdateMs() { return s_last_update_ms; }

size_t snapshotAircraft(Aircraft* out, size_t max_out,
                        unsigned long* out_last_update_ms) {
  if (s_mutex != nullptr) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
  }
  const size_t count =
      s_aircraft_count < max_out ? s_aircraft_count : max_out;
  for (size_t i = 0; i < count; ++i) {
    out[i] = s_aircraft[i];
  }
  if (out_last_update_ms != nullptr) {
    *out_last_update_ms = s_last_update_ms;
  }
  if (s_mutex != nullptr) {
    xSemaphoreGive(s_mutex);
  }
  return count;
}

const char* activeSourceName() { return s_active_name; }

namespace {

/**
 * Fill *out from one aircraft object. Returns false for planes we skip
 * (no position, on the ground, above the altitude ceiling).
 */
bool parsePlane(const JsonObject& plane, Aircraft* out) {
  if (!plane["lat"].is<float>() || !plane["lon"].is<float>()) {
    return false;
  }
  if (isOnGround(plane) && !config::kAdsbShowGroundAircraft) {
    return false;
  }
  // Optional ceiling from the setup portal (unknown altitude is kept).
  const int32_t max_alt = ui::radar::maxAltitudeFt();
  float alt_ft = 0.0f;
  if (max_alt > 0 && altitudeFt(plane, &alt_ft) &&
      alt_ft > static_cast<float>(max_alt)) {
    return false;
  }

  out->lat = plane["lat"].as<float>();
  out->lon = plane["lon"].as<float>();
  out->nose_deg = pickNoseHeading(plane);
  out->track_deg = pickTrackHeading(plane);
  out->gs_knots = pickGroundSpeed(plane);

  // seen_pos: seconds since this position was measured. Use it as the
  // dead-reckoning age offset, capped so a very stale fix isn't flung far.
  float seen_pos = 0.0f;
  readJsonFloat(plane, "seen_pos", &seen_pos);
  if (seen_pos < 0.0f) seen_pos = 0.0f;
  if (seen_pos > 30.0f) seen_pos = 30.0f;
  out->pos_age_ms = static_cast<uint32_t>(seen_pos * 1000.0f);

  fillTagFields(out, plane);
  return true;
}

/**
 * Lets the parser loop look at one byte before handing the stream back to
 * ArduinoJson (which reads objects with read()/readBytes()).
 */
template <typename Inner>
class PushbackReader {
 public:
  explicit PushbackReader(Inner& inner) : inner_(&inner) {}
  int read() {
    if (pending_ >= 0) {
      const int c = pending_;
      pending_ = -1;
      return c;
    }
    return inner_->read();
  }
  size_t readBytes(char* out, size_t length) {
    size_t n = 0;
    while (n < length) {
      const int c = read();
      if (c < 0) break;
      out[n++] = static_cast<char>(c);
    }
    return n;
  }
  void unread(int c) { pending_ = c; }

 private:
  Inner* inner_;
  int pending_ = -1;
};

/** Skip ahead to just after the '[' that opens the "ac" array. */
template <typename R>
bool seekAircraftArray(R& in) {
  // Look for "ac" (with the quotes), then ':' and '['.
  const char* kKey = "\"ac\"";
  size_t matched = 0;
  for (;;) {
    const int c = in.read();
    if (c < 0) return false;
    if (c == kKey[matched]) {
      if (++matched == 4) break;
    } else {
      matched = (c == '"') ? 1 : 0;
    }
  }
  bool colon = false;
  for (;;) {
    const int c = in.read();
    if (c < 0) return false;
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
    if (!colon) {
      if (c != ':') return false;
      colon = true;
      continue;
    }
    return c == '[';
  }
}

bool fetchFrom(const Source& src, double center_lat, double center_lon,
               float fetch_radius_km) {
  const unsigned long started_ms = millis();
  float dist_nm = kmToNauticalMiles(fetch_radius_km);
  if (dist_nm > 250.0f) dist_nm = 250.0f;

  String url = src.prefix;
  url += String(center_lat, 6);
  url += src.mid1;
  url += String(center_lon, 6);
  url += src.mid2;
  url += String(dist_nm, 1);

  // Keep only the fields we render; the rest never reaches RAM.
  JsonDocument filter;
  for (const char* key :
       {"lat", "lon", "true_heading", "mag_heading", "track", "dir", "gs",
        "tas", "ias", "alt_baro", "alt_geom", "seen_pos", "flight", "hex", "t",
        "category", "dbFlags", "squawk", "emergency", "r", "baro_rate",
        "geom_rate"}) {
    filter[key] = true;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.println("adsb: http.begin failed");
    return false;
  }

  // HTTPClient only records Transfer-Encoding in the collected headers when
  // it is asked for up front; _transferEncoding itself is private.
  static const char* kWantedHeaders[] = {"Transfer-Encoding"};
  http.collectHeaders(kWantedHeaders, 1);

  http.setUserAgent("PlaneRadar/3 (ESP32)");
  http.setTimeout(kRequestTimeoutMs);
  const int code = performGetWithPoll(http);
  if (code != HTTP_CODE_OK) {
    Serial.printf("adsb: HTTP %d (heap %u KB, block %u KB)\n", code,
                  static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
                  static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
    http.end();
    return false;
  }

  WiFiClient* stream = http.getStreamPtr();
  if (stream == nullptr) {
    Serial.println("adsb: no response stream");
    http.end();
    return false;
  }

  // On HTTP/1.1 the CDN answers with Transfer-Encoding: chunked, and
  // getStreamPtr() hands back the raw socket -- chunk sizes and all. BodyFramer
  // strips that framing back off.
  const services::http::BodyFraming framing =
      http.header("Transfer-Encoding").equalsIgnoreCase("chunked")
          ? services::http::BodyFraming::kChunked
          : services::http::BodyFraming::kIdentity;

  PollingSocketSource source(http, *stream, kBodyIdleMs, kBodyTotalMs);
  BodyReader body(source, framing, http.getSize());
  PushbackReader<BodyReader> in(body);

  // Read the "ac" array one aircraft at a time. Only one plane is ever held
  // as JSON, so a busy area (Heathrow: 200+) costs no more memory than a
  // quiet one, and we keep the kMaxAircraft nearest rather than the first.
  Aircraft* parsed = fetchScratch();
  float dist_sq[kMaxAircraft];
  size_t n = 0;
  size_t farthest = 0;
  const float cos_lat = cosf(static_cast<float>(center_lat) * 0.01745329252f);
  bool ok = seekAircraftArray(in);
  bool done = false;
  JsonDocument doc;
  while (ok && !done) {
    const int c = in.read();
    if (c < 0) {
      ok = false;  // body ended inside the array
    } else if (c == ']') {
      done = true;
    } else if (c == ',' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
      // separator
    } else if (c != '{') {
      ok = false;
    } else {
      in.unread(c);
      const DeserializationError err =
          deserializeJson(doc, in, DeserializationOption::Filter(filter));
      if (err) {
        Serial.printf("adsb: JSON parse error: %s\n", err.c_str());
        ok = false;
        break;
      }
      Aircraft a = {};
      if (!parsePlane(doc.as<JsonObject>(), &a)) continue;
      const float dy = a.lat - static_cast<float>(center_lat);
      const float dx = (a.lon - static_cast<float>(center_lon)) * cos_lat;
      const float d = dx * dx + dy * dy;
      if (n < kMaxAircraft) {
        parsed[n] = a;
        dist_sq[n] = d;
        if (d > dist_sq[farthest]) farthest = n;
        ++n;
      } else if (d < dist_sq[farthest]) {
        parsed[farthest] = a;  // replace the farthest kept plane
        dist_sq[farthest] = d;
        for (size_t k = 0; k < n; ++k) {
          if (dist_sq[k] > dist_sq[farthest]) farthest = k;
        }
      }
    }
  }
  if (done) body.drain();
  http.end();
  if (!done) {
    if (body.framingError()) {
      Serial.println("adsb: malformed chunked body");
    } else if (body.bytesRead() == 0) {
      Serial.println("adsb: empty response");
    } else if (ok) {
      Serial.printf("adsb: response ended early (%u bytes, %u planes)\n",
                    static_cast<unsigned>(body.bytesRead()),
                    static_cast<unsigned>(n));
    } else {
      Serial.println("adsb: unexpected response format");
    }
    return false;
  }

  // Watchlist matching tokenises the list: do it once here rather than for
  // every plane on every frame.
  for (size_t i = 0; i < n; ++i) {
    Aircraft& a = parsed[i];
    a.watched = ui::radar::watchlistMatches(a.type, a.callsign, a.reg, a.hex);
  }
  estimateTurnRates(parsed, n);
  publish(parsed, n);
  Serial.printf("adsb: %u aircraft (%s, %lu ms) heap %u KB, block %u KB\n",
                static_cast<unsigned>(n), src.name, millis() - started_ms,
                static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
                static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
  return true;
}

}  // namespace

bool fetchUpdate(double center_lat, double center_lon, float fetch_radius_km) {
  const bool backups = ui::radar::settings().backup_sources;
  if (!backups || (s_source != 0 && millis() - s_on_backup_since_ms >= kBackupHoldMs)) {
    s_source = 0;  // (back) to the primary feed
    s_failures = 0;
  }
  const Source& src = kSources[s_source];
  if (fetchFrom(src, center_lat, center_lon, fetch_radius_km)) {
    s_failures = 0;
    s_active_name = src.name;
    return true;
  }
  if (backups && ++s_failures >= kFailuresBeforeSwitch) {
    s_failures = 0;
    s_source = (s_source + 1) % kSourceCount;
    s_on_backup_since_ms = millis();
    Serial.printf("adsb: switching to %s\n", kSources[s_source].name);
  }
  return false;
}

void formatAltitude(const Aircraft& a, char* out, size_t len) {
  formatAltitudeImpl(a, out, len);
}

}  // namespace services::adsb
