#include "services/settings_page.h"

#include <Arduino.h>
#include <WiFi.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/mqtt_publisher.h"
#include "services/radar_location.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"

namespace services::settings_page {

namespace {

WebServer* s_server = nullptr;

// ---------------------------------------------------------------- output ---

/** Streams the page in small pieces so it never needs one big buffer. */
class Page {
 public:
  explicit Page(WebServer& server) : server_(server) {}

  void begin() {
    server_.sendHeader("Cache-Control", "no-store");
    server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server_.send(200, "text/html", "");
  }
  void raw(const char* text) { send(text, strlen(text)); }
  void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
    char buf[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    send(buf, strlen(buf));
  }
  /** HTML-escape user text (host names, time zone strings). */
  void text(const char* s) {
    char buf[160];
    size_t o = 0;
    for (; *s != '\0' && o < sizeof(buf) - 7; ++s) {
      const char* rep = nullptr;
      switch (*s) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;"; break;
        case '>': rep = "&gt;"; break;
        case '"': rep = "&quot;"; break;
        case '\'': rep = "&#39;"; break;
        default: break;
      }
      if (rep != nullptr) {
        const size_t l = strlen(rep);
        memcpy(buf + o, rep, l);
        o += l;
      } else {
        buf[o++] = *s;
      }
    }
    buf[o] = '\0';
    send(buf, o);
  }
  void end() { server_.sendContent("", 0); }

  // --- form helpers ---
  void sectionStart(const char* title, const char* hint = nullptr) {
    printf("<section><h2>%s</h2>", title);
    if (hint != nullptr) printf("<p class=hint>%s</p>", hint);
  }
  void sectionEnd() { raw("</section>"); }

  void checkbox(const char* name, const char* label, bool checked,
                const char* hint = nullptr) {
    printf("<label class=row><input type=checkbox name=%s%s><span>%s", name,
           checked ? " checked" : "", label);
    if (hint != nullptr) printf("<small>%s</small>", hint);
    raw("</span></label>");
  }

  void selectStart(const char* name, const char* label) {
    printf("<label class=field><span>%s</span><select name=%s>", label, name);
  }
  void option(long value, const char* label, long selected) {
    printf("<option value=%ld%s>%s</option>", value,
           value == selected ? " selected" : "", label);
  }
  void selectEnd() { raw("</select></label>"); }

  void input(const char* name, const char* label, const char* type,
             const char* value, const char* extra = "") {
    printf("<label class=field><span>%s</span><input type=%s name=%s %s value=\"",
           label, type, name, extra);
    text(value);
    raw("\"></label>");
  }

 private:
  /**
   * A zero-length chunk ends a chunked HTTP response, so never send an empty
   * piece (an empty field value would otherwise cut the page off).
   */
  void send(const char* data, size_t len) {
    if (len > 0) server_.sendContent(data, len);
  }

  WebServer& server_;
};

constexpr char kHead[] = R"HTML(<!DOCTYPE html><html><head>
<meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>Plane Radar settings</title><style>
:root{--bg:#04101c;--card:#0b1d2e;--line:#16405a;--fg:#e6f1f8;--dim:#8aa4b8;--acc:#32d26a;--warn:#ffb020}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
main{max-width:560px;margin:auto;padding:16px 14px 90px}
header{display:flex;align-items:center;gap:12px;margin:4px 0 14px}
.scope{width:44px;height:44px;border-radius:50%;border:2px solid var(--acc);position:relative;flex:none;background:radial-gradient(circle,#0f3 0 2px,transparent 3px)}
.scope:after{content:"";position:absolute;inset:0;border-radius:50%;background:conic-gradient(rgba(50,210,106,.55),transparent 25%);animation:spin 3s linear infinite}
@keyframes spin{to{transform:rotate(1turn)}}
h1{font-size:22px;margin:0}header p{margin:0;color:var(--dim);font-size:14px}
section{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:12px 14px;margin:12px 0}
h2{font-size:15px;text-transform:uppercase;letter-spacing:.08em;color:var(--acc);margin:2px 0 8px}
.hint{color:var(--dim);font-size:13px;margin:-4px 0 8px}
.row{display:flex;gap:12px;align-items:flex-start;padding:9px 0;border-top:1px solid rgba(255,255,255,.05);cursor:pointer}
.row:first-of-type{border-top:0}.row small{display:block;color:var(--dim);font-size:13px}
.row input{width:22px;height:22px;margin:1px 0 0;accent-color:var(--acc);flex:none}
.field{display:block;padding:7px 0}.field span{display:block;font-size:13px;color:var(--dim);margin-bottom:4px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:0 12px}
input[type=text],input[type=number],input[type=password],select{width:100%;padding:10px;border-radius:9px;border:1px solid var(--line);background:#061524;color:var(--fg);font-size:16px}
.bar{position:fixed;left:0;right:0;bottom:0;background:rgba(4,16,28,.94);border-top:1px solid var(--line);padding:10px 14px}
.bar div{max-width:560px;margin:auto;display:flex;gap:10px}
button,.btn{flex:1;padding:13px;border:0;border-radius:11px;background:var(--acc);color:#002810;font-weight:700;font-size:16px;text-align:center;text-decoration:none;cursor:pointer}
.ghost{background:transparent;color:var(--fg);border:1px solid var(--line);font-weight:500}
.ok{background:rgba(50,210,106,.15);border:1px solid var(--acc);border-radius:11px;padding:10px 12px;margin:10px 0}
dl{display:grid;grid-template-columns:auto 1fr;gap:4px 14px;margin:0;font-size:14px}dt{color:var(--dim)}dd{margin:0}
a{color:var(--acc)}
</style></head><body><main>
<header><div class=scope></div><div><h1>Plane Radar</h1><p>Settings apply straight away &mdash; no restart needed.</p></div></header>
)HTML";

struct TzChoice {
  const char* label;
  const char* posix;
};
constexpr TzChoice kTimeZones[] = {
    {"UK &amp; Ireland", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Eastern Europe", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"US Eastern", "EST5EDT,M3.2.0,M11.1.0"},
    {"US Central", "CST6CDT,M3.2.0,M11.1.0"},
    {"US Mountain", "MST7MDT,M3.2.0,M11.1.0"},
    {"US Pacific", "PST8PDT,M3.2.0,M11.1.0"},
    {"Australia East", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"UTC", "UTC0"},
};
constexpr int kTzCount = sizeof(kTimeZones) / sizeof(kTimeZones[0]);

int tzIndex(const char* posix) {
  for (int i = 0; i < kTzCount; ++i) {
    if (strcmp(kTimeZones[i].posix, posix) == 0) return i;
  }
  return -1;  // custom
}

void hourOptions(Page& p, int selected) {
  for (int h = 0; h < 24; ++h) {
    char label[8];
    snprintf(label, sizeof(label), "%02d:00", h);
    p.option(h, label, selected);
  }
}

void renderStatus(Page& p) {
  p.sectionStart("Status");
  const unsigned long up_s = millis() / 1000UL;
  char clock[24] = "not synced yet";
  struct tm t;
  if (services::clock::localTime(&t)) {
    strftime(clock, sizeof(clock), "%H:%M %a %d %b", &t);
  }
  p.printf(
      "<dl><dt>Aircraft</dt><dd>%u in view</dd>"
      "<dt>Network</dt><dd>%s &middot; %s &middot; %d dBm</dd>"
      "<dt>Time</dt><dd>%s</dd><dt>Home Assistant</dt><dd>%s</dd>"
      "<dt>Up</dt><dd>%lud %luh %lum &middot; %u KB free</dd></dl>",
      static_cast<unsigned>(services::adsb::aircraftCount()),
      WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(),
      static_cast<int>(WiFi.RSSI()), clock, services::mqtt::status(),
      up_s / 86400UL, (up_s / 3600UL) % 24UL, (up_s / 60UL) % 60UL,
      static_cast<unsigned>(ESP.getFreeHeap() / 1024U));
  p.sectionEnd();
}

void handleGet() {
  WebServer& srv = *s_server;
  const ui::radar::Settings s = ui::radar::settingsCopy();
  Page p(srv);
  p.begin();
  p.raw(kHead);
  if (srv.hasArg("saved")) {
    p.raw("<div class=ok>Saved &mdash; the radar has been updated.</div>");
  }
  p.raw("<form method=post action=/radar>");

  // --- Location & range ---
  p.sectionStart("Location &amp; range",
                 "The point the radar is centred on. Tip: right-click a spot "
                 "in Google Maps to copy its coordinates.");
  char lat[16];
  char lon[16];
  snprintf(lat, sizeof(lat), "%.6f", services::location::lat());
  snprintf(lon, sizeof(lon), "%.6f", services::location::lon());
  p.raw("<div class=grid>");
  p.input("lat", "Latitude", "number", lat, "step=any min=-90 max=90");
  p.input("lon", "Longitude", "number", lon, "step=any min=-180 max=180");
  p.raw("</div><div class=grid>");
  const bool miles = ui::radar::useMiles();
  p.selectStart("range", "Range (3rd ring)");
  for (size_t i = 0; i < ui::radar::kRangePresetCount; ++i) {
    char label[12];
    ui::radar::formatRing3Label(label, sizeof(label),
                                ui::radar::kRangePresets[i].ring3_km, miles);
    p.option(static_cast<long>(i), label, ui::radar::rangeIndex());
  }
  p.selectEnd();
  p.selectStart("units", "Distance units");
  p.option(0, "Kilometres", miles ? 1 : 0);
  p.option(1, "Miles", miles ? 1 : 0);
  p.selectEnd();
  p.raw("</div>");
  p.checkbox("runways", "Show airport runways", ui::radar::showRunways());
  p.sectionEnd();

  // --- Display ---
  p.sectionStart("Display");
  p.raw("<div class=grid>");
  p.selectStart("facing", "Top of the screen faces");
  p.option(0, "North", s.facing);
  p.option(1, "East", s.facing);
  p.option(2, "South", s.facing);
  p.option(3, "West", s.facing);
  p.selectEnd();
  p.selectStart("max_alt", "Hide aircraft above");
  p.option(0, "No limit", s.max_alt_ft);
  p.option(3000, "3,000 ft", s.max_alt_ft);
  p.option(5000, "5,000 ft", s.max_alt_ft);
  p.option(10000, "10,000 ft", s.max_alt_ft);
  p.option(15000, "15,000 ft", s.max_alt_ft);
  p.option(20000, "20,000 ft", s.max_alt_ft);
  p.option(30000, "30,000 ft", s.max_alt_ft);
  p.selectEnd();
  p.raw("</div>");
  p.checkbox("alt_colours", "Colour by altitude", s.alt_colours,
             "Orange low &rarr; yellow &rarr; green &rarr; cyan &rarr; violet "
             "high");
  p.checkbox("trails", "Trails", s.trails,
             "A short line showing where each aircraft has been");
  p.checkbox("symbols", "Aircraft type symbols", s.symbols,
             "Helicopters as rotors, light aircraft smaller, heavies larger");
  p.checkbox("focus", "Highlight the nearest aircraft", s.focus,
             "Brackets plus its speed. Double-tap the button to step "
             "through others");
  p.checkbox("clock", "Clock when the sky is empty", s.idle_clock);
  p.sectionEnd();

  // --- Alerts ---
  p.sectionStart("Alerts");
  p.checkbox("mil", "Highlight military aircraft", s.mil,
             "White symbol with a ring");
  p.checkbox("mil_flash", "Flash when a new military aircraft appears",
             s.mil_flash);
  p.checkbox("emergency", "Emergency squawks", s.emergency,
             "7500 / 7600 / 7700: flashing aircraft, code in its tag and a "
             "screen-edge flash");
  p.selectStart("overhead", "&ldquo;Overhead&rdquo; pulse when an aircraft is within");
  p.option(0, "Off", s.overhead_km);
  p.option(1, "1 km", s.overhead_km);
  p.option(2, "2 km", s.overhead_km);
  p.option(3, "3 km", s.overhead_km);
  p.option(5, "5 km", s.overhead_km);
  p.selectEnd();
  p.sectionEnd();

  // --- Routes ---
  p.sectionStart("Routes");
  p.checkbox("routes", "Show flight routes", s.routes,
             "Origin &gt; destination for airline flights, from adsbdb with "
             "hexdb.io as a backup");
  p.sectionEnd();

  // --- Night mode ---
  p.sectionStart("Night mode", "Turns the screen off overnight. A button tap "
                               "wakes it for a minute.");
  p.checkbox("night", "Turn the screen off at night", s.night);
  p.raw("<div class=grid>");
  p.selectStart("night_start", "Off from");
  hourOptions(p, s.night_start);
  p.selectEnd();
  p.selectStart("night_end", "Back on at");
  hourOptions(p, s.night_end);
  p.selectEnd();
  p.raw("</div>");
  const int tz = tzIndex(s.tz);
  p.selectStart("tz_pick", "Time zone");
  for (int i = 0; i < kTzCount; ++i) {
    p.option(i, kTimeZones[i].label, tz);
  }
  p.option(-1, "Custom (below)", tz);
  p.selectEnd();
  p.input("tz_custom", "Custom POSIX time zone (optional)", "text",
          tz < 0 ? s.tz : "", "placeholder=\"e.g. NZST-12NZDT,M9.5.0,M4.1.0/3\"");
  p.sectionEnd();

  // --- Home Assistant ---
  p.sectionStart("Home Assistant",
                 "Publishes sensors over MQTT with auto-discovery (aircraft "
                 "count, nearest flight, military, emergency, overhead). Needs "
                 "an MQTT broker such as the Mosquitto add-on.");
  p.checkbox("mqtt", "Send data to Home Assistant", s.mqtt);
  p.raw("<div class=grid>");
  p.input("mqtt_host", "Broker address", "text", s.mqtt_host,
          "placeholder=\"homeassistant.local\" autocapitalize=off");
  char port[8];
  snprintf(port, sizeof(port), "%u", s.mqtt_port);
  p.input("mqtt_port", "Port", "number", port, "min=1 max=65535");
  p.input("mqtt_user", "Username", "text", s.mqtt_user, "autocapitalize=off");
  p.input("mqtt_pass", "Password", "password", "",
          s.mqtt_pass[0] != '\0' ? "placeholder=\"(unchanged)\""
                                 : "placeholder=\"(none)\"");
  p.raw("</div>");
  p.sectionEnd();

  p.raw("<div class=bar><div><button type=submit>Save</button>"
        "<a class='btn ghost' href=/>WiFi &amp; tools</a></div></div></form>");

  renderStatus(p);
  p.raw("<form method=post action=/radar/reboot "
        "onsubmit=\"return confirm('Restart the radar?')\">"
        "<button class=ghost type=submit>Restart device</button></form>"
        "<p class=hint>To wipe WiFi and all settings, hold the BOOT button for "
        "3 seconds.</p></main></body></html>");
  p.end();
}

long argLong(WebServer& srv, const char* name, long fallback) {
  if (!srv.hasArg(name)) return fallback;
  const String v = srv.arg(name);
  if (v.length() == 0) return fallback;
  return strtol(v.c_str(), nullptr, 10);
}

void copyArg(WebServer& srv, const char* name, char* out, size_t len) {
  if (!srv.hasArg(name)) return;
  String v = srv.arg(name);
  v.trim();
  strncpy(out, v.c_str(), len - 1);
  out[len - 1] = '\0';
}

void handlePost() {
  WebServer& srv = *s_server;

  // Location / range / units live in their own modules.
  if (srv.hasArg("lat") && srv.hasArg("lon")) {
    const String lat = srv.arg("lat");
    const String lon = srv.arg("lon");
    char cur_lat[16];
    char cur_lon[16];
    snprintf(cur_lat, sizeof(cur_lat), "%.6f", services::location::lat());
    snprintf(cur_lon, sizeof(cur_lon), "%.6f", services::location::lon());
    if (lat != cur_lat || lon != cur_lon) {
      if (!services::location::saveFromStrings(lat.c_str(), lon.c_str())) {
        Serial.println("settings: invalid lat/lon ignored");
      }
    }
  }
  ui::radar::rangeSet(static_cast<uint8_t>(
      argLong(srv, "range", ui::radar::rangeIndex())));
  ui::radar::setUseMiles(argLong(srv, "units", 0) == 1);
  ui::radar::setShowRunways(srv.hasArg("runways"));

  ui::radar::Settings s = ui::radar::settingsCopy();
  s.facing = static_cast<uint8_t>(argLong(srv, "facing", s.facing));
  s.max_alt_ft = static_cast<int32_t>(argLong(srv, "max_alt", s.max_alt_ft));
  s.alt_colours = srv.hasArg("alt_colours");
  s.trails = srv.hasArg("trails");
  s.symbols = srv.hasArg("symbols");
  s.focus = srv.hasArg("focus");
  s.idle_clock = srv.hasArg("clock");
  s.mil = srv.hasArg("mil");
  s.mil_flash = srv.hasArg("mil_flash");
  s.emergency = srv.hasArg("emergency");
  s.overhead_km = static_cast<uint8_t>(argLong(srv, "overhead", s.overhead_km));
  s.routes = srv.hasArg("routes");
  s.night = srv.hasArg("night");
  s.night_start = static_cast<uint8_t>(argLong(srv, "night_start", s.night_start));
  s.night_end = static_cast<uint8_t>(argLong(srv, "night_end", s.night_end));

  const long tz = argLong(srv, "tz_pick", -1);
  char custom[sizeof(s.tz)] = "";
  copyArg(srv, "tz_custom", custom, sizeof(custom));
  if (custom[0] != '\0') {
    strncpy(s.tz, custom, sizeof(s.tz) - 1);
  } else if (tz >= 0 && tz < kTzCount) {
    strncpy(s.tz, kTimeZones[tz].posix, sizeof(s.tz) - 1);
  }

  s.mqtt = srv.hasArg("mqtt");
  copyArg(srv, "mqtt_host", s.mqtt_host, sizeof(s.mqtt_host));
  s.mqtt_port = static_cast<uint16_t>(argLong(srv, "mqtt_port", 1883));
  copyArg(srv, "mqtt_user", s.mqtt_user, sizeof(s.mqtt_user));
  if (srv.hasArg("mqtt_pass") && srv.arg("mqtt_pass").length() > 0) {
    copyArg(srv, "mqtt_pass", s.mqtt_pass, sizeof(s.mqtt_pass));
  }
  if (s.mqtt_user[0] == '\0') {
    s.mqtt_pass[0] = '\0';  // no user: no password either
  }

  ui::radar::saveSettings(s);
  services::clock::applyTimezone();

  srv.sendHeader("Location", "/radar?saved=1");
  srv.send(303, "text/plain", "Saved");
}

void handleReboot() {
  s_server->send(200, "text/html",
                 "<meta http-equiv=refresh content='8;url=/radar'>"
                 "<body style='background:#04101c;color:#e6f1f8;font-family:"
                 "sans-serif;text-align:center;padding-top:3em'>"
                 "Restarting&hellip;</body>");
  delay(500);
  ESP.restart();
}

}  // namespace

void registerRoutes(WebServer& server) {
  s_server = &server;
  server.on("/radar", HTTP_GET, handleGet);
  server.on("/radar", HTTP_POST, handlePost);
  server.on("/radar/reboot", HTTP_POST, handleReboot);
}

}  // namespace services::settings_page
