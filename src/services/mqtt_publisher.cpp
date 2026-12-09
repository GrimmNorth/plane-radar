#include "services/mqtt_publisher.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <PubSubClient.h>
#include <WiFi.h>

#include <ArduinoJson.h>

#include <cmath>
#include <cstring>

#include "services/adsb_client.h"
#include "services/radar_location.h"
#include "services/remote.h"
#include "services/route_lookup.h"
#include "services/sky_extras.h"
#include "services/sky_stats.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"

namespace services::mqtt {

namespace {

constexpr unsigned long kRetryMs = 15000;
constexpr uint16_t kBufferSize = 1024;

WiFiClient s_net;
PubSubClient s_client(s_net);

char s_id[8] = "";         // last 3 MAC bytes, e.g. "a1b2c3"
char s_base[32] = "";      // planeradar/a1b2c3
char s_avail[40] = "";     // planeradar/a1b2c3/status
char s_state[40] = "";     // planeradar/a1b2c3/state
char s_nearest[40] = "";   // planeradar/a1b2c3/nearest
char s_host[64] = "";      // PubSubClient keeps a pointer to this
volatile const char* s_status = "Off";

/** Distance (km) from the radar centre, flat-earth (fine at radar ranges). */
float distanceKm(float lat, float lon) {
  const float clat = static_cast<float>(location::lat());
  const float clon = static_cast<float>(location::lon());
  const float dn = (lat - clat) * 111.0f;
  const float de = (lon - clon) * 111.0f * cosf(clat * 0.01745329f);
  return sqrtf(dn * dn + de * de);
}

void addDevice(JsonDocument& doc) {
  JsonObject dev = doc["device"].to<JsonObject>();
  char ident[24];
  snprintf(ident, sizeof(ident), "planeradar_%s", s_id);
  dev["identifiers"].add(ident);
  dev["name"] = "Plane Radar";
  dev["model"] = "ESP32 DevKit + GC9A01";
  dev["manufacturer"] = "ESP32-Plane-Radar";
  char url[48];
  snprintf(url, sizeof(url), "http://%s/radar",
           WiFi.localIP().toString().c_str());
  dev["configuration_url"] = url;
}

void configTopic(char* out, size_t len, const char* component,
                 const char* object) {
  snprintf(out, len, "homeassistant/%s/planeradar_%s/%s/config", component,
           s_id, object);
}

void sendConfig(const char* component, const char* object, JsonDocument& doc) {
  char uid[40];
  snprintf(uid, sizeof(uid), "planeradar_%s_%s", s_id, object);
  doc["unique_id"] = uid;
  doc["availability_topic"] = s_avail;
  addDevice(doc);
  char topic[96];
  configTopic(topic, sizeof(topic), component, object);
  static char payload[kBufferSize - 128];
  const size_t len = serializeJson(doc, payload, sizeof(payload));
  s_client.publish(topic, reinterpret_cast<const uint8_t*>(payload), len, true);
}

/** Empty retained config removes an entity from Home Assistant. */
void removeConfig(const char* component, const char* object) {
  char topic[96];
  configTopic(topic, sizeof(topic), component, object);
  s_client.publish(topic, "", true);
}

void topicFor(char* out, size_t len, const char* leaf) {
  snprintf(out, len, "%s/%s", s_base, leaf);
}

void publishConfig(const char* component, const char* object,
                   const char* name, const char* value_template,
                   const char* icon, const char* unit = nullptr,
                   const char* device_class = nullptr,
                   bool attributes = false) {
  JsonDocument doc;
  char uid[40];
  snprintf(uid, sizeof(uid), "planeradar_%s_%s", s_id, object);
  doc["name"] = name;
  doc["unique_id"] = uid;
  doc["state_topic"] = s_state;
  doc["value_template"] = value_template;
  doc["availability_topic"] = s_avail;
  if (icon != nullptr) doc["icon"] = icon;
  if (unit != nullptr) {
    doc["unit_of_measurement"] = unit;
    doc["state_class"] = "measurement";
  }
  if (device_class != nullptr) doc["device_class"] = device_class;
  if (attributes) doc["json_attributes_topic"] = s_nearest;
  addDevice(doc);

  char topic[96];
  snprintf(topic, sizeof(topic), "homeassistant/%s/planeradar_%s/%s/config",
           component, s_id, object);
  char payload[kBufferSize - 128];
  const size_t len = serializeJson(doc, payload, sizeof(payload));
  s_client.publish(topic, reinterpret_cast<const uint8_t*>(payload), len,
                   true);
}

void publishDiscovery() {
  publishConfig("sensor", "aircraft", "Aircraft", "{{ value_json.count }}",
                "mdi:airplane", "aircraft");
  publishConfig("sensor", "military", "Military aircraft",
                "{{ value_json.military }}", "mdi:shield-airplane",
                "aircraft");
  publishConfig("sensor", "nearest", "Nearest aircraft",
                "{{ value_json.nearest_callsign }}", "mdi:airplane-marker",
                nullptr, nullptr, true);
  publishConfig("sensor", "nearest_distance", "Nearest distance",
                "{{ value_json.nearest_km }}", "mdi:map-marker-distance", "km",
                "distance");
  publishConfig("sensor", "nearest_altitude", "Nearest altitude",
                "{{ value_json.nearest_alt_ft }}", "mdi:altimeter", "ft",
                "distance");
  publishConfig("sensor", "nearest_route", "Nearest route",
                "{{ value_json.nearest_route }}", "mdi:airplane-takeoff");
  publishConfig("binary_sensor", "emergency", "Emergency squawk",
                "{{ 'ON' if value_json.emergency else 'OFF' }}",
                "mdi:alert-octagon", nullptr, "safety");
  publishConfig("binary_sensor", "overhead", "Aircraft overhead",
                "{{ 'ON' if value_json.overhead else 'OFF' }}",
                "mdi:airplane-alert", nullptr, "occupancy");
  publishConfig("binary_sensor", "watchlist", "Watchlist aircraft",
                "{{ 'ON' if value_json.watch else 'OFF' }}", "mdi:binoculars");
  publishConfig("sensor", "planes_today", "Planes today",
                "{{ value_json.planes_today }}", "mdi:counter");
  publishConfig("sensor", "iss_distance", "ISS distance",
                "{{ value_json.iss_km }}", "mdi:space-station", "km",
                "distance");
  publishConfig("sensor", "data_feed", "Data feed", "{{ value_json.feed }}",
                "mdi:cloud-download");

  const ui::radar::Settings s = ui::radar::settingsCopy();
  char cmd[48];
  char st[48];
  if (s.mqtt_control) {
    {
      JsonDocument doc;
      doc["name"] = "Range";
      doc["icon"] = "mdi:radar";
      topicFor(cmd, sizeof(cmd), "range/set");
      topicFor(st, sizeof(st), "range");
      doc["command_topic"] = cmd;
      doc["state_topic"] = st;
      JsonArray opts = doc["options"].to<JsonArray>();
      for (size_t i = 0; i < ui::radar::kRangePresetCount; ++i) {
        char label[12];
        ui::radar::formatRing3Label(label, sizeof(label),
                                    ui::radar::kRangePresets[i].ring3_km,
                                    ui::radar::useMiles());
        opts.add(label);
      }
      sendConfig("select", "range", doc);
    }
    {
      JsonDocument doc;
      doc["name"] = "Screen";
      doc["icon"] = "mdi:monitor";
      topicFor(cmd, sizeof(cmd), "screen/set");
      topicFor(st, sizeof(st), "screen");
      doc["command_topic"] = cmd;
      doc["state_topic"] = st;
      sendConfig("switch", "screen", doc);
    }
    {
      JsonDocument doc;
      doc["name"] = "Night mode";
      doc["icon"] = "mdi:weather-night";
      topicFor(cmd, sizeof(cmd), "night/set");
      topicFor(st, sizeof(st), "night");
      doc["command_topic"] = cmd;
      doc["state_topic"] = st;
      sendConfig("switch", "night_mode", doc);
    }
  } else {
    removeConfig("select", "range");
    removeConfig("switch", "screen");
    removeConfig("switch", "night_mode");
  }
  if (s.messages) {
    JsonDocument doc;
    doc["name"] = "Message";
    doc["icon"] = "mdi:message-text";
    topicFor(cmd, sizeof(cmd), "message/set");
    doc["command_topic"] = cmd;
    doc["max"] = 63;
    doc["mode"] = "text";
    sendConfig("text", "message", doc);
  } else {
    removeConfig("text", "message");
  }
}

// Last control states sent, so they're only republished on change.
int s_pub_range = -1;
int s_pub_screen = -1;
int s_pub_night = -1;
bool s_disc_miles = false;  // units the range options were announced in

void publishControlStates(bool force) {
  char topic[48];
  const int range = ui::radar::rangeIndex();
  if (force || range != s_pub_range) {
    char label[12];
    ui::radar::formatCurrentRing3Label(label, sizeof(label));
    topicFor(topic, sizeof(topic), "range");
    s_client.publish(topic, label, true);
    s_pub_range = range;
  }
  const int screen = services::remote::screenOn() ? 1 : 0;
  if (force || screen != s_pub_screen) {
    topicFor(topic, sizeof(topic), "screen");
    s_client.publish(topic, screen ? "ON" : "OFF", true);
    s_pub_screen = screen;
  }
  const int night = ui::radar::settings().night ? 1 : 0;
  if (force || night != s_pub_night) {
    topicFor(topic, sizeof(topic), "night");
    s_client.publish(topic, night ? "ON" : "OFF", true);
    s_pub_night = night;
  }
}

void onMessage(char* topic, uint8_t* payload, unsigned int len) {
  char value[64];
  const size_t n = len < sizeof(value) - 1 ? len : sizeof(value) - 1;
  memcpy(value, payload, n);
  value[n] = '\0';
  const char* leaf = topic + strlen(s_base) + 1;  // after "planeradar/<id>/"
  const ui::radar::Settings& cur = ui::radar::settings();

  if (strcmp(leaf, "message/set") == 0) {
    services::remote::showMessage(value, 20);
    return;
  }
  if (!cur.mqtt_control) return;
  if (strcmp(leaf, "range/set") == 0) {
    for (size_t i = 0; i < ui::radar::kRangePresetCount; ++i) {
      char label[12];
      ui::radar::formatRing3Label(label, sizeof(label),
                                  ui::radar::kRangePresets[i].ring3_km,
                                  ui::radar::useMiles());
      if (strcmp(label, value) == 0) {
        ui::radar::rangeSet(static_cast<uint8_t>(i));
        Serial.printf("mqtt: range %s\n", label);
      }
    }
  } else if (strcmp(leaf, "screen/set") == 0) {
    services::remote::setScreenOn(strcmp(value, "ON") == 0);
  } else if (strcmp(leaf, "night/set") == 0) {
    ui::radar::Settings s = ui::radar::settingsCopy();
    s.night = strcmp(value, "ON") == 0;
    ui::radar::saveSettings(s);
  }
}

/** Only these settings need a reconnect / new discovery when they change. */
bool mqttSettingsDiffer(const ui::radar::Settings& a,
                        const ui::radar::Settings& b) {
  return a.mqtt != b.mqtt || a.mqtt_port != b.mqtt_port ||
         strcmp(a.mqtt_host, b.mqtt_host) != 0 ||
         strcmp(a.mqtt_user, b.mqtt_user) != 0 ||
         strcmp(a.mqtt_pass, b.mqtt_pass) != 0 ||
         a.mqtt_control != b.mqtt_control || a.messages != b.messages;
}

/** What the state message needs, gathered under the adsb lock (no list copy). */
struct Summary {
  size_t count;
  int military;
  bool has_nearest;
  float nearest_km;
  adsb::Aircraft nearest;
  bool has_emergency;
  adsb::Aircraft emergency;
  bool has_watch;
  adsb::Aircraft watch;
};

void summarize(const adsb::Aircraft& p, void* ctx) {
  Summary& s = *static_cast<Summary*>(ctx);
  ++s.count;
  const float d = distanceKm(p.lat, p.lon);
  if (!s.has_nearest || d < s.nearest_km) {
    s.has_nearest = true;
    s.nearest_km = d;
    s.nearest = p;
  }
  if (p.military) ++s.military;
  if (p.emergency && !s.has_emergency) {
    s.has_emergency = true;
    s.emergency = p;
  }
  if (!s.has_watch &&
      ui::radar::watchlistMatches(p.type, p.callsign, p.reg, p.hex)) {
    s.has_watch = true;
    s.watch = p;
  }
}

void publishState() {
  static Summary sum;
  memset(&sum, 0, sizeof(sum));
  adsb::visitAircraft(summarize, &sum);

  const size_t n = sum.count;
  const int military = sum.military;
  const float nearest_km = sum.nearest_km;
  const uint8_t overhead_km = ui::radar::settings().overhead_km;

  JsonDocument doc;
  doc["count"] = n;
  doc["military"] = military;
  doc["emergency"] = sum.has_emergency;
  if (sum.has_emergency) {
    doc["emergency_callsign"] = sum.emergency.callsign;
    doc["emergency_squawk"] = sum.emergency.squawk;
  }
  doc["overhead"] = overhead_km > 0 && sum.has_nearest &&
                    nearest_km <= static_cast<float>(overhead_km);
  doc["watch"] = sum.has_watch;
  if (sum.has_watch) doc["watch_callsign"] = sum.watch.callsign;
  doc["planes_today"] = services::stats::today().planes;
  const services::extras::Iss iss = services::extras::iss();
  if (iss.valid) {
    doc["iss_km"] = static_cast<int>(lroundf(iss.distance_km));
  } else {
    doc["iss_km"] = nullptr;
  }
  doc["feed"] = adsb::activeSourceName();

  JsonDocument near;
  if (sum.has_nearest) {
    const adsb::Aircraft& p = sum.nearest;
    char route[12] = "";
    if (p.has_flight) routes::cachedRoute(p.callsign, route, sizeof(route));
    doc["nearest_callsign"] = p.callsign;
    doc["nearest_km"] = roundf(nearest_km * 10.0f) / 10.0f;
    if (p.alt_known) {
      doc["nearest_alt_ft"] = p.alt_ft;
    } else {
      doc["nearest_alt_ft"] = nullptr;
    }
    doc["nearest_route"] = route[0] != '\0' ? route : "Unknown";

    near["callsign"] = p.callsign;
    near["hex"] = p.hex;
    near["type"] = p.type;
    near["route"] = route;
    near["distance_km"] = roundf(nearest_km * 10.0f) / 10.0f;
    if (p.alt_known) near["altitude_ft"] = p.alt_ft;
    near["speed_kt"] = static_cast<int>(lroundf(p.gs_knots));
    near["track"] = static_cast<int>(lroundf(p.track_deg));
    near["squawk"] = p.squawk;
    near["category"] = p.category;
    near["military"] = p.military;
    near["latitude"] = p.lat;
    near["longitude"] = p.lon;
  } else {
    doc["nearest_callsign"] = "None";
    doc["nearest_km"] = nullptr;
    doc["nearest_alt_ft"] = nullptr;
    doc["nearest_route"] = "None";
  }

  char payload[768];
  size_t len = serializeJson(doc, payload, sizeof(payload));
  s_client.publish(s_state, reinterpret_cast<const uint8_t*>(payload), len);
  len = serializeJson(near, payload, sizeof(payload));
  s_client.publish(s_nearest, reinterpret_cast<const uint8_t*>(payload), len);
}

/** Point PubSubClient at the broker; resolves "name.local" via mDNS. */
bool configureServer(const ui::radar::Settings& s) {
  strncpy(s_host, s.mqtt_host, sizeof(s_host) - 1);
  s_host[sizeof(s_host) - 1] = '\0';

  IPAddress ip;
  if (ip.fromString(s_host)) {
    s_client.setServer(ip, s.mqtt_port);
    return true;
  }
  const size_t len = strlen(s_host);
  if (len > 6 && strcasecmp(s_host + len - 6, ".local") == 0) {
    char name[64];
    snprintf(name, sizeof(name), "%.*s", static_cast<int>(len - 6), s_host);
    ip = MDNS.queryHost(name, 2000);
    if (ip == IPAddress(0, 0, 0, 0)) {
      return false;
    }
    s_client.setServer(ip, s.mqtt_port);
    return true;
  }
  s_client.setServer(s_host, s.mqtt_port);  // normal DNS name
  return true;
}

void task(void*) {
  uint32_t seen_generation = 0;
  unsigned long last_attempt_ms = 0;
  unsigned long last_published_update = 0;
  bool need_discovery = false;
  ui::radar::Settings s = ui::radar::settingsCopy();

  for (;;) {
    const uint32_t gen = ui::radar::settingsGeneration();
    if (gen != seen_generation) {
      seen_generation = gen;
      const ui::radar::Settings fresh = ui::radar::settingsCopy();
      const bool reconnect = mqttSettingsDiffer(s, fresh);
      s = fresh;
      if (reconnect && s_client.connected()) {
        s_client.publish(s_avail, "offline", true);
        s_client.disconnect();  // reconnect with the new settings
        last_attempt_ms = 0;
      }
    }

    if (!s.mqtt || s.mqtt_host[0] == '\0') {
      s_status = s.mqtt ? "No broker address set" : "Off";
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) {
      s_status = "Waiting for WiFi";
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }

    if (!s_client.connected()) {
      if (last_attempt_ms != 0 && millis() - last_attempt_ms < kRetryMs) {
        vTaskDelay(pdMS_TO_TICKS(250));
        continue;
      }
      last_attempt_ms = millis();
      if (!configureServer(s)) {
        s_status = "Can't find broker (.local name)";
        continue;
      }
      char client_id[24];
      snprintf(client_id, sizeof(client_id), "plane-radar-%s", s_id);
      const bool ok =
          s.mqtt_user[0] != '\0'
              ? s_client.connect(client_id, s.mqtt_user, s.mqtt_pass, s_avail,
                                 0, true, "offline")
              : s_client.connect(client_id, s_avail, 0, true, "offline");
      if (!ok) {
        const int rc = s_client.state();
        s_status = (rc == MQTT_CONNECT_BAD_CREDENTIALS ||
                    rc == MQTT_CONNECT_UNAUTHORIZED)
                       ? "Broker refused the username/password"
                       : "Can't connect to broker";
        Serial.printf("mqtt: connect failed (%d)\n", rc);
        continue;
      }
      Serial.printf("mqtt: connected to %s\n", s_host);
      s_client.publish(s_avail, "online", true);
      char sub[48];
      snprintf(sub, sizeof(sub), "%s/+/set", s_base);
      s_client.subscribe(sub);
      need_discovery = true;
      last_published_update = 0;
    }

    if (ui::radar::useMiles() != s_disc_miles) {
      need_discovery = true;  // range labels changed (km <-> mi)
    }
    if (need_discovery) {
      s_disc_miles = ui::radar::useMiles();
      publishDiscovery();
      publishControlStates(true);
      need_discovery = false;
    } else {
      publishControlStates(false);
    }
    s_status = "Connected";
    s_client.loop();

    const unsigned long update = adsb::lastUpdateMs();
    if (update != 0 && update != last_published_update) {
      last_published_update = update;
      publishState();
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

}  // namespace

void start() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  snprintf(s_id, sizeof(s_id), "%02x%02x%02x", mac[3], mac[4], mac[5]);
  snprintf(s_base, sizeof(s_base), "planeradar/%s", s_id);
  snprintf(s_avail, sizeof(s_avail), "%s/status", s_base);
  snprintf(s_state, sizeof(s_state), "%s/state", s_base);
  snprintf(s_nearest, sizeof(s_nearest), "%s/nearest", s_base);
  s_client.setBufferSize(kBufferSize);
  s_client.setCallback(onMessage);
  s_client.setSocketTimeout(5);
  xTaskCreatePinnedToCore(task, "mqtt", 6144, nullptr, 1, nullptr, 0);
}

const char* status() { return const_cast<const char*>(s_status); }

}  // namespace services::mqtt
