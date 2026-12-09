#include "services/sky_extras.h"

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <ArduinoJson.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cmath>

#include "services/radar_location.h"
#include "ui/radar_options.h"

namespace services::extras {

namespace {

constexpr unsigned long kWeatherEveryMs = 15UL * 60UL * 1000UL;
constexpr unsigned long kWeatherRetryMs = 2UL * 60UL * 1000UL;
constexpr unsigned long kIssEveryMs = 15000UL;
constexpr unsigned long kIssFarEveryMs = 60000UL;  // when it's far away
/** ISS (~420 km up) is above the horizon within roughly this ground range. */
constexpr float kIssHorizonKm = 2200.0f;
constexpr int kTimeoutMs = 5000;

SemaphoreHandle_t s_mutex = nullptr;
Weather s_weather = {};
Iss s_iss = {};
unsigned long s_weather_next_ms = 0;
unsigned long s_iss_next_ms = 0;

bool getJson(const String& url, JsonDocument& doc, const JsonDocument& filter) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  if (!http.begin(client, url)) return false;
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  const int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return false;
  }
  const DeserializationError err = deserializeJson(
      doc, http.getString(), DeserializationOption::Filter(filter));
  http.end();
  return !err;
}

bool due(unsigned long next_ms) {
  return next_ms == 0 || static_cast<long>(millis() - next_ms) >= 0;
}

void fetchWeather() {
  String url = "https://api.open-meteo.com/v1/forecast?latitude=";
  url += String(location::lat(), 4);
  url += "&longitude=";
  url += String(location::lon(), 4);
  url += "&current=temperature_2m,wind_speed_10m,wind_direction_10m,weather_code";

  JsonDocument filter;
  filter["current"]["temperature_2m"] = true;
  filter["current"]["wind_speed_10m"] = true;
  filter["current"]["wind_direction_10m"] = true;
  filter["current"]["weather_code"] = true;
  JsonDocument doc;
  if (!getJson(url, doc, filter) || doc["current"].isNull()) {
    s_weather_next_ms = millis() + kWeatherRetryMs;
    return;
  }
  Weather w;
  w.valid = true;
  w.temp_c = doc["current"]["temperature_2m"] | 0.0f;
  w.wind_kmh = doc["current"]["wind_speed_10m"] | 0.0f;
  w.wind_dir_deg = doc["current"]["wind_direction_10m"] | 0.0f;
  w.code = doc["current"]["weather_code"] | 0;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_weather = w;
  xSemaphoreGive(s_mutex);
  s_weather_next_ms = millis() + kWeatherEveryMs;
  Serial.printf("weather: %.1f C, wind %.0f km/h\n", w.temp_c, w.wind_kmh);
}

void fetchIss() {
  JsonDocument filter;
  filter["latitude"] = true;
  filter["longitude"] = true;
  filter["altitude"] = true;
  JsonDocument doc;
  if (!getJson("https://api.wheretheiss.at/v1/satellites/25544", doc, filter)) {
    s_iss_next_ms = millis() + kIssFarEveryMs;
    return;
  }
  Iss iss;
  iss.valid = true;
  iss.lat = doc["latitude"] | 0.0f;
  iss.lon = doc["longitude"] | 0.0f;
  iss.alt_km = doc["altitude"] | 420.0f;

  // Great-circle distance and initial bearing from the radar centre.
  constexpr float kR = 6371.0f;
  constexpr float kRad = 0.01745329252f;
  const float lat1 = static_cast<float>(location::lat()) * kRad;
  const float lon1 = static_cast<float>(location::lon()) * kRad;
  const float lat2 = iss.lat * kRad;
  const float lon2 = iss.lon * kRad;
  const float dlat = lat2 - lat1;
  const float dlon = lon2 - lon1;
  const float a = sinf(dlat / 2) * sinf(dlat / 2) +
                  cosf(lat1) * cosf(lat2) * sinf(dlon / 2) * sinf(dlon / 2);
  iss.distance_km = 2.0f * kR * atan2f(sqrtf(a), sqrtf(1.0f - a));
  const float y = sinf(dlon) * cosf(lat2);
  const float x = cosf(lat1) * sinf(lat2) - sinf(lat1) * cosf(lat2) * cosf(dlon);
  float brg = atan2f(y, x) / kRad;
  if (brg < 0.0f) brg += 360.0f;
  iss.bearing_deg = brg;
  iss.above_horizon = iss.distance_km < kIssHorizonKm;

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const bool was_above = s_iss.above_horizon;
  s_iss = iss;
  xSemaphoreGive(s_mutex);
  if (iss.above_horizon && !was_above) {
    Serial.printf("ISS above the horizon (%.0f km away)\n", iss.distance_km);
  }
  // Poll faster when it's anywhere near.
  s_iss_next_ms = millis() + (iss.distance_km < kIssHorizonKm * 2.0f
                                  ? kIssEveryMs
                                  : kIssFarEveryMs);
}

}  // namespace

void init() {
  if (s_mutex == nullptr) s_mutex = xSemaphoreCreateMutex();
}

void tick() {
  if (WiFi.status() != WL_CONNECTED) return;
  // A TLS connection needs a large free block; leave it for the radar feed.
  if (ESP.getMaxAllocHeap() < 45000) return;
  const ui::radar::Settings& s = ui::radar::settings();
  if (s.iss && due(s_iss_next_ms)) {
    fetchIss();
    return;  // one request per call keeps the radar feed on time
  }
  if (!s.iss && s_iss.valid) {
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_iss = {};
    xSemaphoreGive(s_mutex);
  }
  if (s.weather && s.idle_clock && due(s_weather_next_ms)) {
    fetchWeather();
  }
}

Weather weather() {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const Weather w = s_weather;
  xSemaphoreGive(s_mutex);
  return w;
}

Iss iss() {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const Iss i = s_iss;
  xSemaphoreGive(s_mutex);
  return i;
}

const char* weatherText(int code) {
  if (code == 0) return "Clear";
  if (code <= 2) return "Partly cloudy";
  if (code == 3) return "Overcast";
  if (code == 45 || code == 48) return "Fog";
  if (code >= 51 && code <= 57) return "Drizzle";
  if (code >= 61 && code <= 67) return "Rain";
  if (code >= 71 && code <= 77) return "Snow";
  if (code >= 80 && code <= 82) return "Showers";
  if (code == 85 || code == 86) return "Snow showers";
  if (code >= 95) return "Thunder";
  return "";
}

}  // namespace services::extras
