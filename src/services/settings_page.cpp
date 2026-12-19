#include "services/settings_page.h"

#include <Arduino.h>
#include <WiFi.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "config.h"
#include "services/adsb_client.h"
#include "services/clock.h"
#include "services/map_picker.h"
#include "services/radar_location.h"
#include "services/remote.h"
#include "services/route_lookup.h"
#include "services/sky_stats.h"
#include "services/updater.h"
#include "services/watchdog.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"

namespace services::settings_page {

namespace {

WebServer* s_server = nullptr;

bool refuseBadHost(WebServer& srv);  // defined below with the other checks
bool otaOpen();                      // browser updates: on, and still within the window

// Browser firmware upload (WiFiManager's /update) takes any firmware, signed
// or not, so it only stays open for a short while after it is switched on.
constexpr unsigned long kOtaWindowMs = 10UL * 60UL * 1000UL;
unsigned long s_ota_opened_ms = 0;

// Text for a place in an HTML page: the few characters that matter, escaped.
void escapeHtml(const char* in, char* out, size_t len) {
  size_t o = 0;
  for (; in != nullptr && *in != '\0' && o + 7 < len; ++in) {
    const char* rep = nullptr;
    switch (*in) {
      case '&': rep = "&amp;"; break;
      case '<': rep = "&lt;"; break;
      case '>': rep = "&gt;"; break;
      case '"': rep = "&quot;"; break;
      case '\'': rep = "&#39;"; break;
      default: break;
    }
    if (rep != nullptr) {
      const size_t l = strlen(rep);
      memcpy(out + o, rep, l);
      o += l;
    } else {
      out[o++] = *in;
    }
  }
  out[o] = '\0';
}

// ---------------------------------------------------------------- output ---

// WebServer keeps whether the reply is chunked to itself; read it.
struct ServerPeek : WebServer {
  static bool chunked(WebServer& s) { return static_cast<ServerPeek&>(s)._chunked; }
};

/**
 * Streams the page in ~1 KB pieces through a small fixed buffer.
 *
 * WebServer's own sendContent() gives up after a few tries when the network
 * stack is short of memory (e.g. while a secure download runs on the other
 * core), and skips the chunk header if an 11-byte malloc fails; either way
 * the browser is left waiting. This writes each piece itself, framing the
 * chunk without allocating and retrying a busy socket for up to 10 s.
 */
class Page {
 public:
  explicit Page(WebServer& server) : server_(server) {}

  void begin(const char* type = "text/html") {
    server_.sendHeader("Cache-Control", "no-store");
    server_.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server_.send(200, type, "");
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
  /** A JSON string value, quoted and escaped. */
  void jsonString(const char* s) {
    char buf[200];
    size_t o = 0;
    buf[o++] = '"';
    for (; *s != '\0' && o < sizeof(buf) - 8; ++s) {
      const unsigned char c = static_cast<unsigned char>(*s);
      if (c == '"' || c == '\\') {
        buf[o++] = '\\';
        buf[o++] = static_cast<char>(c);
      } else if (c < 0x20) {
        o += snprintf(buf + o, sizeof(buf) - o, "\\u%04x", c);
      } else {
        buf[o++] = static_cast<char>(c);
      }
    }
    buf[o++] = '"';
    send(buf, o);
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
  void end() {
    flush();
    if (ok_ && ServerPeek::chunked(server_)) {
      server_.sendContent("", 0);  // last chunk; tiny, then WebServer is done
    }
  }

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
    while (len > 0 && ok_) {
      const size_t n = std::min(len, sizeof(buf_) - used_);
      memcpy(buf_ + used_, data, n);
      used_ += n;
      data += n;
      len -= n;
      if (used_ == sizeof(buf_)) flush();
    }
  }

  void flush() {
    if (used_ == 0 || !ok_) return;
    const bool chunked = ServerPeek::chunked(server_);
    if (chunked) {
      char head[12];
      const int h = snprintf(head, sizeof(head), "%x\r\n", static_cast<unsigned>(used_));
      ok_ = writeAll(head, h);
    }
    if (ok_) ok_ = writeAll(buf_, used_);
    if (ok_ && chunked) ok_ = writeAll("\r\n", 2);
    if (!ok_) Serial.println("Web: page send failed (connection lost)");
    used_ = 0;
  }

  bool writeAll(const char* data, size_t len) {
    WiFiClient client = server_.client();
    const unsigned long start = millis();
    while (len > 0) {
      const size_t n = client.write(reinterpret_cast<const uint8_t*>(data), len);
      if (n > 0) {
        data += n;
        len -= n;
      } else if (!client.connected() || millis() - start > 10000UL) {
        return false;
      } else {
        delay(5);  // network buffers full: let them drain
      }
    }
    return true;
  }

  WebServer& server_;
  // One page is sent at a time (main loop only), so the buffer is shared
  // rather than taking 1 KB of the loop task's small stack.
  static char buf_[1024];
  size_t used_ = 0;
  bool ok_ = true;
};
char Page::buf_[1024];

constexpr char kHead[] = R"HTML(<!DOCTYPE html><html><head>
<meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>Plane Radar settings</title><link rel=icon href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'%3E%3Ccircle cx='32' cy='32' r='30' fill='%2304101c' stroke='%2332d26a' stroke-width='4'/%3E%3Cpath d='M32 32L32 5A27 27 0 0 1 59 32Z' fill='%2332d26a' fill-opacity='.4'/%3E%3Ccircle cx='32' cy='32' r='4' fill='%2300ff33'/%3E%3C/svg%3E"><meta name=theme-color content=#04101c><style>
:root{--bg:#04101c;--card:#0b1d2e;--line:#16405a;--fg:#e6f1f8;--dim:#8aa4b8;--acc:#32d26a;--warn:#ffb020}
.warn{color:var(--warn);font-weight:600}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
main{max-width:560px;margin:auto;padding:16px 14px 120px}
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
.schemes{display:grid;gap:8px}
.sch{display:flex;align-items:center;gap:12px;padding:12px;border:1px solid var(--line);border-radius:12px;cursor:pointer}
.sch input{width:20px;height:20px;accent-color:var(--acc);margin:0;flex:none}
.sch b{flex:1;font-weight:500;min-width:0}
.sch:has(input:checked){border-color:var(--acc);box-shadow:0 0 0 1px var(--acc)}
.field .chips{display:flex;gap:6px;margin:0;font-size:0}.chips i{display:block;flex:none;width:20px;height:20px;border-radius:50%;border:1px solid rgba(255,255,255,.25)}
input[type=text],input[type=number],input[type=password],select{width:100%;padding:10px;border-radius:9px;border:1px solid var(--line);background:#061524;color:var(--fg);font-size:16px}
.bar{position:fixed;left:0;right:0;bottom:0;background:rgba(4,16,28,.94);border-top:1px solid var(--line);padding:10px 14px}
.bar div{max-width:560px;margin:auto;display:flex;gap:10px}
button,.btn{flex:1;padding:13px;border:0;border-radius:11px;background:var(--acc);color:#002810;font-weight:700;font-size:16px;text-align:center;text-decoration:none;cursor:pointer}
.ghost{background:transparent;color:var(--fg);border:1px solid var(--line);font-weight:500}
.ok{background:rgba(50,210,106,.15);border:1px solid var(--acc);border-radius:11px;padding:10px 12px;margin:10px 0}
dl{display:grid;grid-template-columns:auto 1fr;gap:6px 14px;margin:0;font-size:14px}dl+dl{margin-top:12px;padding-top:12px;border-top:1px solid rgba(255,255,255,.06)}dl+.hint{margin-top:12px}.hint+form,dl+form{margin-top:12px}form+form{margin-top:8px}dt{color:var(--dim)}dd{margin:0}
a{color:var(--acc)}code{color:var(--fg)}
.sub{margin:10px 0 2px;border-top:1px solid rgba(255,255,255,.06);padding-top:6px}.sub>summary{cursor:pointer;padding:8px 0;color:var(--acc);font-weight:600}
.more>summary{cursor:pointer;padding:12px 14px;margin:12px 0;border:1px dashed var(--line);border-radius:14px;color:var(--acc);font-weight:600}
.bar2{display:flex;gap:10px;margin-top:10px}
table{width:100%;border-collapse:collapse;font-size:14px}th,td{text-align:left;padding:6px 4px;border-top:1px solid rgba(255,255,255,.06)}
th{color:var(--dim);font-weight:500}.tag{font-size:11px;padding:1px 5px;border-radius:5px;margin-left:4px}
.mil{background:#b4ff3c;color:#000}.wat{background:#ff4fd8;color:#000}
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

// Places for the "Try a busy airspace" list. The picker only fills the
// location and time zone fields in the browser; nothing changes until Save.
// tz is an index into kTimeZones, or -1 to use the POSIX string instead.
struct Place {
  const char* region;
  const char* label;
  const char* lat;
  const char* lon;
  int tz;
  const char* posix;
};
constexpr Place kPlaces[] = {
    {"Europe", "London Heathrow", "51.470", "-0.454", 0, ""},
    {"Europe", "Central London", "51.507", "-0.128", 0, ""},
    {"Europe", "Amsterdam Schiphol", "52.310", "4.768", 1, ""},
    {"Europe", "Paris Charles de Gaulle", "49.010", "2.548", 1, ""},
    {"Europe", "Frankfurt", "50.038", "8.562", 1, ""},
    {"Europe", "Ramstein Air Base (military)", "49.437", "7.600", 1, ""},
    {"Europe", "Istanbul", "41.275", "28.752", -1, "TRT-3"},
    {"Middle East &amp; Asia", "Dubai", "25.253", "55.366", -1, "GST-4"},
    {"Middle East &amp; Asia", "Delhi", "28.556", "77.100", -1, "IST-5:30"},
    {"Middle East &amp; Asia", "Singapore Changi", "1.364", "103.991", -1, "SGT-8"},
    {"Middle East &amp; Asia", "Hong Kong", "22.308", "113.915", -1, "HKT-8"},
    {"Middle East &amp; Asia", "Tokyo Haneda", "35.549", "139.780", -1, "JST-9"},
    {"Oceania", "Sydney", "-33.946", "151.177", 7, ""},
    {"Oceania", "Auckland", "-37.008", "174.792", -1,
     "NZST-12NZDT,M9.5.0,M4.1.0/3"},
    {"Africa", "Johannesburg", "-26.139", "28.246", -1, "SAST-2"},
    {"Americas", "Atlanta", "33.641", "-84.428", 3, ""},
    {"Americas", "Chicago O'Hare", "41.978", "-87.905", 4, ""},
    {"Americas", "Denver", "39.856", "-104.674", 5, ""},
    {"Americas", "Los Angeles", "33.942", "-118.408", 6, ""},
    {"Americas", "Honolulu", "21.318", "-157.922", -1, "HST10"},
    {"Americas", "Mexico City", "19.436", "-99.072", -1, "CST6"},
    {"Americas", "Sao Paulo", "-23.432", "-46.470", -1, "BRT3"},
};

void hourOptions(Page& p, int selected) {
  for (int h = 0; h < 24; ++h) {
    char label[8];
    snprintf(label, sizeof(label), "%02d:00", h);
    p.option(h, label, selected);
  }
}

void renderUpdateStatus(Page& p) {
  using services::updater::State;
  const services::updater::Status u = services::updater::status();
  char checked[24] = "";
  if (u.checked_ms != 0) {
    const unsigned long mins = (millis() - u.checked_ms) / 60000UL;
    if (mins < 60) {
      snprintf(checked, sizeof(checked), ", checked %lum ago", mins);
    } else {
      snprintf(checked, sizeof(checked), ", checked %luh ago", mins / 60UL);
    }
  }
  p.raw("<dl><dt>Updates</dt><dd>");
  if (u.rolled_back) {
    p.raw("<span class=warn>The last update didn't start, so the radar went "
          "back to this version.</span><br>");
  }
  bool can_check = true;
  switch (u.state) {
    case State::kDisabled:
      p.raw("Off");
      can_check = false;
      break;
    case State::kIdle: p.raw("Not checked yet"); break;
    case State::kChecking:
      p.raw("Checking&hellip;");
      can_check = false;
      break;
    case State::kUpToDate: p.printf("Up to date%s", checked); break;
    case State::kAvailable:
      p.printf("<b>v%s available</b>%s", u.latest, checked);
      break;
    case State::kDownloading:
      p.printf("Downloading v%s: %u%%", u.latest,
               static_cast<unsigned>(u.progress));
      can_check = false;
      break;
    case State::kRestarting:
      p.raw("Installed, restarting&hellip;");
      can_check = false;
      break;
    case State::kError:
      p.text(u.error);
      break;
  }
  p.raw("</dd></dl>");
  if (u.state == State::kAvailable) {
    // What's new, one point per line ("- " bullets allowed).
    static char notes[620];
    if (services::updater::releaseNotes(notes, sizeof(notes))) {
      p.printf("<div class=hint><b>What's new in v%s</b><ul style='margin:4px 0 8px;padding-left:18px'>",
               u.latest);
      char* line = notes;
      while (line != nullptr && *line != '\0') {
        char* next = strchr(line, '\n');
        if (next != nullptr) *next++ = '\0';
        while (*line == ' ' || *line == '-' || *line == '*') ++line;
        const size_t n = strlen(line);
        if (n > 0 && line[n - 1] == '\r') line[n - 1] = '\0';
        if (*line != '\0') {
          p.raw("<li>");
          p.text(line);
          p.raw("</li>");
        }
        line = next;
      }
      p.raw("</ul></div>");
    }
    p.printf("<form method=post action=/radar/update/install "
             "onsubmit=\"return confirm('Install v%s now? The radar restarts "
             "when it is done.')\"><button type=submit>Install v%s</button>"
             "</form>",
             u.latest, u.latest);
  }
  if (can_check) {
    p.raw("<form method=post action=/radar/update/check><button class=ghost "
          "type=submit>Check for updates</button></form>");
  }
}

void renderStatus(Page& p) {
  p.sectionStart("Status");
  // Below ~30 KB in one piece, secure (HTTPS) connections start failing.
  char ssid_esc[240];
  escapeHtml(WiFi.SSID().c_str(), ssid_esc, sizeof(ssid_esc));
  const uint32_t block = ESP.getMaxAllocHeap();
  const bool tight = block < 30000;
  const unsigned long up_s = millis() / 1000UL;
  char clock[24] = "not synced yet";
  struct tm t;
  if (services::clock::localTime(&t)) {
    strftime(clock, sizeof(clock), "%H:%M %a %d %b", &t);
  }
  p.printf(
      "<dl><dt>Firmware</dt><dd>v%s &middot; %s</dd>"
      "<dt>Aircraft</dt><dd>%u in view</dd>"
      "<dt>Network</dt><dd>%s &middot; %s &middot; %d dBm</dd>"
      "<dt>Time</dt><dd>%s</dd><dt>Data feed</dt><dd>%s</dd>"
      "<dt>Up</dt><dd>%lud %luh %lum</dd>"
      "<dt>Last restart</dt><dd>%s</dd>"
      "<dt>Memory</dt><dd%s>%u KB free, largest block %u KB%s</dd>",
      config::kFirmwareVersion,
      config::kBoardL ? "L (2.1&Prime;)" : "S (1.28&Prime;)",
      static_cast<unsigned>(services::adsb::aircraftCount()),
      ssid_esc, WiFi.localIP().toString().c_str(),
      static_cast<int>(WiFi.RSSI()), clock, services::adsb::activeSourceName(),
      up_s / 86400UL, (up_s / 3600UL) % 24UL, (up_s / 60UL) % 60UL,
      services::watchdog::lastRestartReason(),
      tight ? " class=warn" : "",
      static_cast<unsigned>(ESP.getFreeHeap() / 1024U),
      static_cast<unsigned>(block / 1024U),
      tight ? " &middot; tight" : "");
  p.printf("<dt>Task stack</dt><dd>%.1f KB spare (lowest)</dd>",
           services::watchdog::fetchStackSpare() / 1024.0);
  p.printf("<dt>Memory low point</dt><dd>%u KB free, smallest block %u KB "
           "(since start)</dd></dl>",
           static_cast<unsigned>(services::watchdog::lowestFreeHeap() / 1024U),
           static_cast<unsigned>(services::watchdog::smallestBlock() / 1024U));
  renderUpdateStatus(p);
  p.sectionEnd();

  const services::stats::DayStats d = services::stats::today();
  p.sectionStart("Today");
  p.printf("<dl><dt>Planes seen</dt><dd>%u (%u military)</dd>",
           static_cast<unsigned>(d.planes), static_cast<unsigned>(d.military));
  char v[16];
  if (d.highest_ft > 0) {
    ui::radar::formatAltitude(false, true, d.highest_ft, v, sizeof(v));
    p.printf("<dt>Highest</dt><dd>%s &middot; %s</dd>", d.highest_cs, v);
  }
  if (d.lowest_ft > 0) {
    ui::radar::formatAltitude(false, true, d.lowest_ft, v, sizeof(v));
    p.printf("<dt>Lowest</dt><dd>%s &middot; %s</dd>", d.lowest_cs, v);
  }
  if (d.fastest_kt > 0) {
    ui::radar::formatSpeed(static_cast<float>(d.fastest_kt), v, sizeof(v));
    p.printf("<dt>Fastest</dt><dd>%s &middot; %s</dd>", d.fastest_cs, v);
  }
  if (d.closest_km >= 0.0f) {
    ui::radar::formatDistance(d.closest_km, v, sizeof(v));
    p.printf("<dt>Closest</dt><dd>%s &middot; %s</dd>", d.closest_cs, v);
  }
  p.raw("</dl><div class=bar2><a class='btn ghost' href=/radar/live>Live view</a>"
        "<a class='btn ghost' href=/radar/log>Spotted log</a></div>");
  p.sectionEnd();
}

struct PageBusy {
  PageBusy() { services::watchdog::pageBegin(); }
  ~PageBusy() { services::watchdog::pageEnd(); }
};

void handleGet() {
  if (refuseBadHost(*s_server)) return;
  PageBusy busy;  // holds the download task off while this page is sent
  WebServer& srv = *s_server;
  otaOpen();  // switches browser updates off if their time is up
  const ui::radar::Settings s = ui::radar::settingsCopy();
  Page p(srv);
  p.begin();
  p.raw(kHead);
  if (srv.hasArg("saved")) {
    p.raw("<div class=ok>Saved &mdash; the radar has been updated.</div>");
  }
  p.raw("<form method=post action=/radar>");

  // --- Location & time zone ---
  p.sectionStart("Location &amp; time zone",
                 "The point the radar is centred on. Type the coordinates or "
                 "pick the spot on a map.");
  char lat[16];
  char lon[16];
  snprintf(lat, sizeof(lat), "%.6f", services::location::lat());
  snprintf(lon, sizeof(lon), "%.6f", services::location::lon());
  p.raw("<div class=grid>");
  p.input("lat", "Latitude", "number", lat, "step=any min=-90 max=90");
  p.input("lon", "Longitude", "number", lon, "step=any min=-180 max=180");
  p.raw("</div>");
  // Map picker: loads Leaflet and OpenStreetMap tiles in your browser only
  // when the button is pressed. Tap the map (or drag the pin) to set the
  // coordinates above, then Save.
  p.raw("<button type=button class=ghost id=mapbtn data-lat='[name=lat]' "
        "data-lon='[name=lon]'>Pick on a map</button>");
  p.raw(services::map_picker::kTail);
  const int tz = tzIndex(s.tz);
  // Quick-pick list: fills the fields above and the time zone below. Nothing
  // is saved until Save. Saved places are the spots kept with a
  // name below.
  p.raw("<label class=field><span>Try a busy airspace (changes location and "
        "time zone)</span><select id=place><option value=''>Choose a place"
        "&hellip;</option>");
  bool any_saved = false;
  for (int i = 0; i < services::location::kMaxPlaces; ++i) {
    if (!services::location::placeUsed(i)) continue;
    if (!any_saved) {
      p.raw("<optgroup label=\"Saved places\">");
      any_saved = true;
    }
    const char* ptz = services::location::placeTz(i);
    p.printf("<option value=\"%.6f|%.6f|%d|",
             services::location::placeLat(i), services::location::placeLon(i),
             tzIndex(ptz));
    p.text(ptz);
    p.raw("\">");
    p.text(services::location::placeName(i));
    p.raw("</option>");
  }
  if (any_saved) p.raw("</optgroup>");
  const char* region = "";
  for (const Place& pl : kPlaces) {
    if (strcmp(pl.region, region) != 0) {
      if (region[0] != '\0') p.raw("</optgroup>");
      p.printf("<optgroup label=\"%s\">", pl.region);
      region = pl.region;
    }
    p.printf("<option value=\"%s|%s|%d|%s\">%s</option>", pl.lat, pl.lon,
             pl.tz, pl.posix, pl.label);
  }
  p.raw("</optgroup></select></label>");
  // Saved places: name this location and press Save to keep it. They live on
  // this radar only (they are never sent anywhere). Pick one from the list
  // above, then Save, to move the radar there.
  p.input("place_name", "Save this location as a place (optional)", "text", "",
          "maxlength=16 placeholder=\"e.g. Home\"");
  p.raw("<p class=hint>Type a name and press Save. Up to 5 places, kept on "
        "this radar only. Changing place starts today's counts and the spotted "
        "log again.</p>");
  for (int i = 0; i < services::location::kMaxPlaces; ++i) {
    if (!services::location::placeUsed(i)) continue;
    char fname[20];
    snprintf(fname, sizeof(fname), "forget_place_%d", i);
    char flabel[48];
    snprintf(flabel, sizeof(flabel), "Forget %s", services::location::placeName(i));
    p.checkbox(fname, flabel, false);
  }
  p.selectStart("tz_pick", "Time zone");
  for (int i = 0; i < kTzCount; ++i) {
    p.option(i, kTimeZones[i].label, tz);
  }
  p.option(-1, "Custom (below)", tz);
  p.selectEnd();
  p.input("tz_custom", "Custom POSIX time zone (optional)", "text",
          tz < 0 ? s.tz : "", "placeholder=\"e.g. NZST-12NZDT,M9.5.0,M4.1.0/3\"");
  p.checkbox("show_place", "Show the place name on the radar", s.show_place,
             "At the bottom of the screen. Only when the radar knows the name: "
             "a busy airspace or saved place you picked, or one you named below");
  p.raw("<input type=hidden name=cur_name id=cur_name>"
        "<input type=hidden name=cur_name_ll id=cur_name_ll>");
  p.raw("<script>(function(){var d=document,la=d.querySelector('[name=lat]'),"
        "lo=d.querySelector('[name=lon]'),tp=d.querySelector('[name=tz_pick]'),"
        "tc=d.querySelector('[name=tz_custom]'),cn=d.getElementById('cur_name'),"
        "cl=d.getElementById('cur_name_ll');"
        "d.getElementById('place').onchange=function(){var v=this.value;"
        "if(!v)return;var a=v.split('|');"
        "la.value=a[0];lo.value=a[1];tp.value=a[2];tc.value=a[3];"
        "cn.value=this.options[this.selectedIndex].text;cl.value=a[0]+'|'+a[1];"
        "};})();"
        "</script>");
  p.sectionEnd();

  // --- Range & units ---
  p.sectionStart("Range &amp; units");
  p.raw("<div class=grid>");
  const bool miles = ui::radar::useMiles();
  p.selectStart("range", "Range (distance to the 3rd ring)");
  for (size_t i = 0; i < ui::radar::kRangePresetCount; ++i) {
    char label[12];
    ui::radar::formatRing3Label(label, sizeof(label),
                                ui::radar::kRangePresets[i].ring3_km, miles);
    p.option(static_cast<long>(i), label, ui::radar::rangeIndex());
  }
  p.selectEnd();
  p.selectStart("units", "Distance");
  p.option(0, "Kilometres", miles ? 1 : 0);
  p.option(1, "Miles", miles ? 1 : 0);
  p.selectEnd();
  p.selectStart("alt_unit", "Altitude");
  p.option(0, "Feet", s.alt_unit);
  p.option(1, "Metres", s.alt_unit);
  p.selectEnd();
  p.selectStart("speed_unit", "Speed");
  p.option(0, "Knots", s.speed_unit);
  p.option(1, "mph", s.speed_unit);
  p.option(2, "km/h", s.speed_unit);
  p.selectEnd();
  p.selectStart("max_alt", "Hide aircraft above");
  p.option(0, "No limit", s.max_alt_ft);
  {
    // Stored in feet; labelled in the chosen altitude unit.
    static const struct { long ft; const char* feet; const char* metres; } kAlts[] = {
        {3000, "3,000 ft", "900 m"},     {5000, "5,000 ft", "1,500 m"},
        {10000, "10,000 ft", "3,000 m"}, {15000, "15,000 ft", "4,600 m"},
        {20000, "20,000 ft", "6,100 m"}, {30000, "30,000 ft", "9,100 m"}};
    for (const auto& a : kAlts) {
      p.option(a.ft, s.alt_unit == 1 ? a.metres : a.feet, s.max_alt_ft);
    }
  }
  p.selectEnd();
  p.raw("</div>");
  p.raw("<p class=hint>You can also change the range on the radar: hold the "
        "button for a second.</p>");
  p.sectionEnd();

  // --- Look ---
  p.sectionStart("Look", "How the radar is drawn.");
  p.raw("<div class=grid>");
  p.selectStart("facing", "Top of the screen faces");
  p.option(0, "North", s.facing);
  p.option(1, "East", s.facing);
  p.option(2, "South", s.facing);
  p.option(3, "West", s.facing);
  p.selectEnd();
  p.selectStart("plane_style", "Aircraft style");
  p.option(0, "Arrows", s.plane_style);
  p.option(1, "Planes", s.plane_style);
  p.selectEnd();
  p.raw("</div>");
  // Colour scheme: a list with colour chips, so the choice can be seen.
  p.raw("<div class=field><span>Colour scheme</span><div class=schemes>");
  for (int i = 0; i < config::kSchemeCount; ++i) {
    const config::UiScheme& sc = config::kSchemes[i];
    p.printf("<label class=sch><input type=radio name=scheme value=%d%s><b>%s</b><span class=chips>",
             i, i == s.scheme ? " checked" : "", sc.name);
    const config::Rgb chips[] = {sc.line, sc.ring, sc.accent, sc.text, sc.warn};
    for (const config::Rgb& c : chips) {
      p.printf("<i style=\"background:#%02x%02x%02x\"></i>", c.r, c.g, c.b);
    }
    p.raw("</span></label>");
  }
  p.raw("</div></div>");
  p.checkbox("alt_colours", "Colour by altitude", s.alt_colours,
             "Orange low &rarr; amber &rarr; yellow &rarr; green &rarr; cyan "
             "&rarr; violet high");
  p.checkbox("symbols", "Aircraft type symbols", s.symbols,
             "Helicopters as rotors, light aircraft smaller, heavies larger. "
             "With Planes, each type gets its own shape");
  p.checkbox("trails", "Trails", s.trails,
             "A short line showing where each aircraft has been");
  p.checkbox("focus", "Highlight the nearest aircraft", s.focus,
             "Brackets plus its speed");
  p.checkbox("climb", "Climb / descend arrows", s.climb_arrows,
             "Green up or orange down arrow next to the altitude");
  p.checkbox("trackline", "Heading line on each aircraft", s.track_lines,
             "The short line in front of a plane: longer means faster");
  p.selectStart("ring_labels", "Distance on the rings");
  p.option(0, "Outer ring only, with km or mi", s.ring_labels ? 1 : 0);
  p.option(1, "Every ring, numbers only", s.ring_labels ? 1 : 0);
  p.selectEnd();
  p.checkbox("sweep", "Radar sweep", s.sweep, "Rotating sweep line, just for looks");
  p.sectionEnd();

  // --- On the map ---
  p.sectionStart("On the map", "Extra things drawn behind the planes.");
  p.checkbox("runways", "Show airport runways", ui::radar::showRunways());
  p.checkbox("medium_airports", "Include medium airports", s.medium_airports,
             "Regional airports too, not just the big ones");
  p.checkbox("edge_dots", "Dots for planes beyond the range", s.edge_dots,
             "A dot on the outer ring pointing at each plane that is out of range");
  p.sectionEnd();

  // --- When the sky is empty ---
  p.sectionStart("When the sky is empty");
  p.checkbox("clock", "Clock when the sky is empty", s.idle_clock);
  p.checkbox("idle_stats", "Planes today and daily records under the clock",
             s.idle_stats);
  p.sectionEnd();

  // --- Labels ---
  p.sectionStart("Labels", "On the radar, tap the button for plane info and "
                           "again for the next plane.");
  p.selectStart("auto_info", "How labels appear");
  p.option(0, "Off (label the planes below)", s.auto_info);
  for (int sec : {3, 5, 8, 12}) {
    char name[48];
    snprintf(name, sizeof(name), "One plane at a time, %d s each", sec);
    p.option(sec, name, s.auto_info);
  }
  p.selectEnd();
  p.selectStart("label_count", "How many to label");
  p.option(3, "Nearest 3 aircraft", s.label_count);
  p.option(4, "Nearest 4 aircraft", s.label_count);
  p.option(6, "Nearest 6 aircraft", s.label_count);
  p.option(10, "Nearest 10 aircraft", s.label_count);
  p.option(0, "Every aircraft", s.label_count);
  p.option(ui::radar::kNoLabels, "No labels (symbols only)", s.label_count);
  p.selectEnd();
  p.selectStart("text_scale", "Text size");
  for (int pct : {80, 90, 100, 110, 120, 130}) {
    char name[8];
    snprintf(name, sizeof(name), "%d%%", pct);
    p.option(pct, name, s.text_scale);
  }
  p.selectEnd();
  p.checkbox("short_labels", "Short labels", s.short_labels,
             "Callsign and route only. The highlighted plane also shows "
             "type and altitude");
  p.checkbox("routes", "Show flight routes", s.routes,
             "Origin &gt; destination for airline flights, from adsbdb with "
             "hexdb.io as a backup");
  p.sectionEnd();

  // --- Alerts (the basics) ---
  p.sectionStart("Alerts", "Military aircraft are lime and watchlist aircraft "
                           "pink, each with a ring and MIL or WATCH under the "
                           "callsign. Emergencies are red. An alert also "
                           "flashes an arc on the screen edge pointing "
                           "toward the plane.");
  p.checkbox("mil", "Highlight military aircraft", s.mil);
  p.checkbox("emergency", "Emergency squawks", s.emergency,
             "7500 / 7600 / 7700: flashing aircraft, code in its label and a "
             "red arc on the screen edge");
  p.checkbox("watch", "Watchlist alerts", s.watch,
             "A pink arc on the screen edge when a match appears");
  p.checkbox("mil_flash", "Flash when a new military aircraft appears",
             s.mil_flash, "A lime arc on the screen edge pointing toward it");
  p.selectStart("alert_style", "Edge arc for military, watchlist and emergency");
  p.option(0, "Flash (on and off)", s.alert_pulse ? 1 : 0);
  p.option(1, "Gentle pulse (fades in and out)", s.alert_pulse ? 1 : 0);
  p.selectEnd();
  p.selectStart("overhead", "&ldquo;Overhead&rdquo; pulse when an aircraft is within");
  p.option(0, "Off", s.overhead_km);
  p.option(1, "1 km", s.overhead_km);
  p.option(2, "2 km", s.overhead_km);
  p.option(3, "3 km", s.overhead_km);
  p.option(5, "5 km", s.overhead_km);
  p.selectEnd();
  p.raw("<p class=hint id=watch_hint>Add what you want to be told about, "
        "separated by commas. Examples: <b>A388</b> (Airbus A380), <b>B748</b> "
        "(Boeing 747-8), <b>H47</b> (Chinook), <b>RRR</b> (RAF flights), "
        "<b>BAW</b> (British Airways), <b>G-EUPT</b> (one aircraft by registration) or "
        "<b>43c6f2</b> (one aircraft by hex code).</p>");
  p.input("watchlist", "Watchlist (comma separated)", "text", s.watchlist,
          "maxlength=95 autocapitalize=characters "
          "placeholder=\"A388, RRR, G-EUPT, 43c6f2\"");
  p.sectionEnd();

  // --- Night mode ---
  if (config::kHasBacklight) {
    p.sectionStart("Screen &amp; night mode",
                   "Night mode turns the screen off or dims it overnight. A "
                   "button tap wakes a switched-off screen for a minute.");
    p.selectStart("brightness", "Brightness");
    for (int pct : {100, 80, 60, 40, 25, 10}) {
      char name[8];
      snprintf(name, sizeof(name), "%d%%", pct);
      p.option(pct, name, s.brightness);
    }
    p.selectEnd();
    p.checkbox("night", "Night mode", s.night);
    p.selectStart("night_dim", "At night");
    p.option(0, "Turn the screen off", s.night_dim);
    for (int pct : {5, 10, 20, 40}) {
      char name[16];
      snprintf(name, sizeof(name), "Dim to %d%%", pct);
      p.option(pct, name, s.night_dim);
    }
    p.selectEnd();
  } else {
    p.sectionStart("Night mode",
                   "This screen can't dim, so night mode switches it fully off "
                   "(from sunset in winter afternoons, if that option is on). "
                   "A button press wakes it for a minute.");
    p.checkbox("night", "Turn the screen off at night", s.night);
  }
  p.checkbox("night_sun", "From sunset to sunrise", s.night_sun,
             "Follows the sun at the radar's location, instead of the hours "
             "below");
  p.raw("<div class=grid id=night_hours>");
  p.selectStart("night_start", "Off from");
  hourOptions(p, s.night_start);
  p.selectEnd();
  p.selectStart("night_end", "Back on at");
  hourOptions(p, s.night_end);
  p.selectEnd();
  p.raw("</div>");
  p.raw("<details class=sub><summary>Adjust the screen position</summary>");
  {
    char x[8];
    char y[8];
    char r[8];
    snprintf(x, sizeof(x), "%d", s.shift_x);
    snprintf(y, sizeof(y), "%d", s.shift_y);
    snprintf(r, sizeof(r), "%d", s.rotate_deg);
    p.raw("<div class=grid>");
    p.input("shift_x", "Move right (px)", "number", x, "min=-20 max=20 step=1");
    p.input("shift_y", "Move down (px)", "number", y, "min=-20 max=20 step=1");
    p.raw("</div>");
    p.input("rotate_deg", "Rotate (degrees clockwise)", "number", r,
            "min=-15 max=15 step=1");
    p.raw("<p class=hint>If the screen sits off-centre or slightly twisted in "
          "its case, nudge it here. Negative numbers move it left or up, or "
          "turn it anticlockwise. Rotating turns the map; text stays level. "
          "0 = no change.</p>");
  }

  p.raw("</details>");
  p.sectionEnd();

  // --- Updates & system ---
  p.sectionStart("Updates &amp; system");
  p.checkbox("backup_sources", "Use backup data feeds", s.backup_sources,
             "Switch to adsb.lol if adsb.fi stops "
             "answering, back after 10 minutes");
  p.selectStart("updates", "Updates from GitHub");
  p.option(1, "Tell me when there's a new version", s.updates);
  p.option(2, "Install new versions automatically", s.updates);
  p.option(0, "Off", s.updates);
  p.selectEnd();
  p.raw("<p class=hint>Checks once a day for a new signed version. Anything "
        "not signed with the project's key is ignored, and a version that "
        "doesn't work rolls back by itself.</p>");
  p.checkbox("ota", "Allow firmware updates from the browser", s.ota,
             "Upload <code>firmware.bin</code> on the <a href=/update>update "
             "page</a> instead of plugging in USB. Switches itself off after "
             "10 minutes. Anyone on your WiFi could use it while it is on");
  p.checkbox("messages", "Show messages on the screen", s.messages,
             "Sent with <code>/radar/message?text=Hello</code>");
  p.checkbox("nightly_restart", "Restart every night", s.nightly_restart,
             "A quick, quiet reboot to start each day with fresh memory");
  p.selectStart("restart_hour", "Restart at");
  hourOptions(p, s.restart_hour);
  p.selectEnd();
  p.sectionEnd();
  // Show an option only while the one it depends on is switched on. Hidden
  // fields are still submitted, so nothing is lost by hiding them.
  p.printf("<script>(function(){var d=document,N=%u;",
           static_cast<unsigned>(ui::radar::kNoLabels));
  p.raw("function q(n){return d.querySelector('[name='+n+']');}"
           "function on(n){var e=q(n);return !!(e&&e.checked);}"
           "function v(n){var e=q(n);return e?e.value:'';}"
           "function el(k){var e=q(k);if(e)return e.closest('label')||e;"
           "return d.getElementById(k);}"
           "var R=[['idle_stats',function(){return on('clock');}],"
           "['medium_airports',function(){return on('runways');}],"
           "['short_labels',function(){return v('label_count')!=N||v('auto_info')!='0';}],"
           "['label_count',function(){return v('auto_info')=='0';}],"
           "['watchlist',function(){return on('watch');}],"
           "['watch_hint',function(){return on('watch');}],"
           "['night_sun',function(){return on('night');}],"
           "['night_dim',function(){return on('night');}],"
           "['night_hours',function(){return on('night')&&!on('night_sun');}],"
           "['restart_hour',function(){return on('nightly_restart');}],"
           "['tz_custom',function(){return v('tz_pick')=='-1';}]];"
           "function upd(){R.forEach(function(r){var e=el(r[0]);"
           "if(e)e.style.display=r[1]()?'':'none';});}"
           "d.addEventListener('change',upd);upd();})();</script>");

  p.raw("<div class=bar><div><button type=submit>Save</button>"
        "<a class='btn ghost' href=/>WiFi &amp; tools</a></div></div></form>");

  renderStatus(p);
  p.raw("<section><h2>Backup</h2>"
        "<p class=hint>Save your settings to a file, or load them back after a "
        "reset. The file includes your location, so keep it private. Browser "
        "updates are never switched on by a restore.</p>"
        // bar2, not bar: .bar is the fixed Save bar at the bottom of the page.
        "<div class=bar2><a class='btn ghost' href=/radar/backup.json>"
        "Download settings</a>"
        "<label class='btn ghost'>Restore from file<input type=file "
        "id=restore accept='.json,application/json' hidden></label></div>"
        "<p class=hint id=restore_msg></p></section>"
        "<script>"
        "document.getElementById('restore').onchange=async e=>{"
        "const m=document.getElementById('restore_msg'),f=e.target.files[0];"
        "e.target.value='';if(!f)return;"
        "try{const b=JSON.parse(await f.text());"
        "if(b._format!=='plane-radar-settings')throw 0;"
        // Start from the current settings so a backup from an older version
        // keeps today's values for anything it doesn't mention.
        "const cur=await(await fetch('/radar/backup.json',{cache:'no-store'}))"
        ".json(),x=b._model&&cur._model&&b._model!==cur._model;"
        // A backup from the other screen size: keep this radar's own
        // screen-specific settings (the S can't dim, the L has a backlight).
        "if(!confirm(x?'This backup is from the '+b._model+' radar. Night "
        "mode, brightness, screen position and text size keep this radar\\'s "
        "own values; everything else is replaced. Continue?':"
        "'Replace the current settings with this backup?'))return;"
        "if(x)for(const k of['night','night_start','night_end','night_sun',"
        "'night_dim','brightness','shift_x','shift_y','rotate_deg','text_scale'])"
        "delete b[k];"
        "const all=Object.assign(cur,b),q=new URLSearchParams();"
        "for(const[k,v]of Object.entries(all)){if(k[0]==='_'||v===false)continue;"
        "q.append(k,v===true?'on':String(v))}"
        "const r=await fetch('/radar',{method:'POST',body:q});"
        "if(!r.ok)throw 0;location='/radar?saved=1'}"
        "catch(x){m.textContent='Couldn\\'t restore that file. Is it a Plane "
        "Radar settings backup?'}}"
        "</script>");
  p.raw("<form method=post action=/radar/reboot "
        "onsubmit=\"return confirm('Restart the radar?')\">"
        "<button class=ghost type=submit>Restart device</button></form>"
        "<p class=hint>To wipe WiFi and all settings, hold the BOOT button for "
        "20 seconds while the radar is showing (not in plane info).</p>"
        "</main></body></html>");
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

// DNS rebinding: a website can point its own name at the radar's address, so
// the browser treats the radar as part of that site. Such requests still carry
// the website's name in the Host header, so only answer to the radar's own
// names and addresses.
bool hostAllowed(const String& host_port) {
  String host = host_port;
  const int colon = host.indexOf(':');
  if (colon >= 0) host = host.substring(0, colon);
  host.toLowerCase();
  if (host.isEmpty()) return true;  // very old clients send no Host
  if (host == WiFi.localIP().toString() || host == WiFi.softAPIP().toString()) {
    return true;
  }
  const String name = config::kPortalHostname;
  static const char* kSuffixes[] = {"", ".local", ".lan", ".home",
                                    ".home.arpa", ".localdomain"};
  for (const char* suffix : kSuffixes) {
    if (host == name + suffix) return true;
  }
  return false;
}

bool refuseBadHost(WebServer& srv) {
  if (hostAllowed(srv.hostHeader())) return false;
  Serial.printf("Web: refused request for host '%s'\n", srv.hostHeader().c_str());
  srv.send(403, "text/plain", "Refused: unknown host name");
  return true;
}

// Browsers add Origin (and usually Referer) to form posts and fetches. If
// either names a different site than the one being asked, another page is
// trying to change the radar behind the user's back: refuse. Requests with
// neither header (curl, Home Assistant, shortcuts) are let through.
bool sameSite(WebServer& srv) {
  const String host = srv.hostHeader();
  for (const char* name : {"Origin", "Referer"}) {
    if (!srv.hasHeader(name)) continue;
    const String v = srv.header(name);
    if (v.isEmpty()) continue;
    const int scheme = v.indexOf("://");
    if (scheme < 0) return false;  // includes "null" (sandboxed pages)
    const int start = scheme + 3;
    int end = v.indexOf('/', start);
    if (end < 0) end = v.length();
    if (!v.substring(start, end).equalsIgnoreCase(host)) return false;
  }
  return true;
}

bool refuseCrossSite(WebServer& srv) {
  if (refuseBadHost(srv)) return true;
  if (sameSite(srv)) return false;
  Serial.println("Settings: refused a request from another website");
  srv.send(403, "text/plain", "Refused: request came from another website");
  return true;
}

void handlePost() {
  WebServer& srv = *s_server;
  if (refuseCrossSite(srv)) return;

  // Location / range / units live in their own modules.
  bool location_moved = false;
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
      } else {
        location_moved = true;
        services::adsb::refreshNow();  // show the new area without the wait
        services::stats::resetForNewPlace();  // counts for the old place no longer fit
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
  s.plane_style = static_cast<uint8_t>(argLong(srv, "plane_style", s.plane_style) == 1 ? 1 : 0);
  s.focus = srv.hasArg("focus");
  s.idle_clock = srv.hasArg("clock");
  s.mil = srv.hasArg("mil");
  s.mil_flash = srv.hasArg("mil_flash");
  s.alert_pulse = argLong(srv, "alert_style", s.alert_pulse ? 1 : 0) == 1;
  s.emergency = srv.hasArg("emergency");
  s.overhead_km = static_cast<uint8_t>(argLong(srv, "overhead", s.overhead_km));
  s.routes = srv.hasArg("routes");
  s.label_count = static_cast<uint8_t>(argLong(srv, "label_count", s.label_count));
  s.auto_info = static_cast<uint8_t>(argLong(srv, "auto_info", s.auto_info));
  s.short_labels = srv.hasArg("short_labels");
  s.text_scale = static_cast<uint8_t>(argLong(srv, "text_scale", s.text_scale));
  s.shift_x = static_cast<int8_t>(std::max(-20L, std::min(20L, argLong(srv, "shift_x", s.shift_x))));
  s.shift_y = static_cast<int8_t>(std::max(-20L, std::min(20L, argLong(srv, "shift_y", s.shift_y))));
  s.rotate_deg = static_cast<int8_t>(std::max(-15L, std::min(15L, argLong(srv, "rotate_deg", s.rotate_deg))));
  s.medium_airports = srv.hasArg("medium_airports");
  s.night = srv.hasArg("night");
  s.night_start = static_cast<uint8_t>(argLong(srv, "night_start", s.night_start));
  s.night_end = static_cast<uint8_t>(argLong(srv, "night_end", s.night_end));
  s.night_sun = srv.hasArg("night_sun");
  s.brightness = static_cast<uint8_t>(argLong(srv, "brightness", s.brightness));
  s.night_dim = static_cast<uint8_t>(argLong(srv, "night_dim", s.night_dim));
  s.alt_unit = static_cast<uint8_t>(argLong(srv, "alt_unit", s.alt_unit));
  s.speed_unit = static_cast<uint8_t>(argLong(srv, "speed_unit", s.speed_unit));

  const long tz = argLong(srv, "tz_pick", -1);
  char custom[sizeof(s.tz)] = "";
  copyArg(srv, "tz_custom", custom, sizeof(custom));
  if (custom[0] != '\0') {
    strncpy(s.tz, custom, sizeof(s.tz) - 1);
  } else if (tz >= 0 && tz < kTzCount) {
    strncpy(s.tz, kTimeZones[tz].posix, sizeof(s.tz) - 1);
  }
  for (int i = 0; i < services::location::kMaxPlaces; ++i) {
    char fname[20];
    snprintf(fname, sizeof(fname), "forget_place_%d", i);
    if (srv.hasArg(fname)) services::location::forgetPlace(i);
  }
  char place_name[services::location::kPlaceNameMax + 8] = "";
  copyArg(srv, "place_name", place_name, sizeof(place_name));
  {
    // Name of where the radar is now: a name typed to save the place, or the
    // busy airspace / saved place picked from the list (only if the
    // coordinates still match that choice). Moving by hand clears it.
    char pick[40] = "";
    char pick_ll[40] = "";
    copyArg(srv, "cur_name", pick, sizeof(pick));
    copyArg(srv, "cur_name_ll", pick_ll, sizeof(pick_ll));
    double pa = 0.0, po = 0.0;
    const bool pick_ok = pick[0] != '\0' && sscanf(pick_ll, "%lf|%lf", &pa, &po) == 2 &&
                         fabs(pa - services::location::lat()) < 0.0015 &&
                         fabs(po - services::location::lon()) < 0.0015;
    if (place_name[0] != '\0' && !services::location::isFactoryDefault()) {
      services::location::setCurrentName(place_name);
    } else if (pick_ok) {
      services::location::setCurrentName(pick);
    } else if (location_moved) {
      services::location::setCurrentName("");
    }
  }
  if (place_name[0] != '\0' && !services::location::isFactoryDefault()) {
    if (!services::location::savePlace(place_name, s.tz)) {
      Serial.println("settings: place not saved (no name or no room)");
    }
  }

  s.climb_arrows = srv.hasArg("climb");
  s.sweep = srv.hasArg("sweep");
  s.edge_dots = srv.hasArg("edge_dots");
  s.show_place = srv.hasArg("show_place");
  {
    const long scheme = argLong(srv, "scheme", s.scheme);
    s.scheme = (scheme >= 0 && scheme < config::kSchemeCount) ? static_cast<uint8_t>(scheme) : 0;
  }
  s.track_lines = srv.hasArg("trackline");
  s.ring_labels = argLong(srv, "ring_labels", s.ring_labels ? 1 : 0) == 1;
  s.idle_stats = srv.hasArg("idle_stats");
  s.watch = srv.hasArg("watch");
  copyArg(srv, "watchlist", s.watchlist, sizeof(s.watchlist));
  s.messages = srv.hasArg("messages");
  s.backup_sources = srv.hasArg("backup_sources");
  otaOpen();  // normalise first: an expired window counts as off
  const bool ota_was_on = ui::radar::settings().ota;
  s.ota = srv.hasArg("ota");
  if (s.ota && !ota_was_on) s_ota_opened_ms = millis();
  s.nightly_restart = srv.hasArg("nightly_restart");
  s.restart_hour = static_cast<uint8_t>(argLong(srv, "restart_hour", s.restart_hour));
  s.updates = static_cast<uint8_t>(argLong(srv, "updates", s.updates));


  ui::radar::saveSettings(s);
  services::clock::applyTimezone();

  srv.sendHeader("Location", "/radar?saved=1");
  srv.send(303, "text/plain", "Saved");
}

// ---------------------------------------------------------------- updates ---

void handleUpdateCheck() {
  WebServer& srv = *s_server;
  if (refuseCrossSite(srv)) return;
  services::updater::requestCheck();
  srv.send(200, "text/html",
           "<meta http-equiv=refresh content='20;url=/radar'>"
           "<body style='background:#04101c;color:#e6f1f8;font-family:"
           "sans-serif;text-align:center;padding-top:3em'>"
           "Checking GitHub for a new version&hellip;</body>");
}

void handleUpdateInstall() {
  WebServer& srv = *s_server;
  if (refuseCrossSite(srv)) return;
  if (services::updater::status().state !=
      services::updater::State::kAvailable) {
    srv.sendHeader("Location", "/radar");
    srv.send(303, "text/plain", "Nothing to install");
    return;
  }
  services::updater::requestInstall();
  srv.send(200, "text/html",
           "<meta http-equiv=refresh content='90;url=/radar'>"
           "<body style='background:#04101c;color:#e6f1f8;font-family:"
           "sans-serif;text-align:center;padding-top:3em'>"
           "Installing&hellip; the radar shows progress on its screen and "
           "restarts when it is done. This page reloads in 90 seconds.</body>");
}

// ----------------------------------------------------------------- backup ---

// Settings as JSON, using the settings form's own field names, so restoring is
// just posting them back to /radar (the page's script does that). Browser
// updates are left out on purpose: a restore never switches them on.
void handleBackup() {
  WebServer& srv = *s_server;
  if (refuseBadHost(srv)) return;
  const ui::radar::Settings s = ui::radar::settingsCopy();
  auto b = [](bool v) { return v ? "true" : "false"; };
  srv.sendHeader("Content-Disposition",
                 "attachment; filename=\"plane-radar-settings.json\"");
  Page p(srv);
  p.begin("application/json");
  p.printf("{\n\"_format\":\"plane-radar-settings\",\"_firmware\":\"%s\","
           "\"_model\":\"%s\",\n",
           config::kFirmwareVersion, config::kBoardL ? "L" : "S");
  p.printf("\"lat\":\"%.6f\",\"lon\":\"%.6f\",\"range\":%u,\"units\":%d,"
           "\"runways\":%s,\n",
           services::location::lat(), services::location::lon(),
           static_cast<unsigned>(ui::radar::rangeIndex()),
           ui::radar::useMiles() ? 1 : 0, b(ui::radar::showRunways()));
  p.printf("\"facing\":%u,\"max_alt\":%ld,\"alt_colours\":%s,\"trails\":%s,"
           "\"symbols\":%s,\"plane_style\":%u,\"focus\":%s,\"clock\":%s,\"idle_stats\":%s,"
           "\"climb\":%s,\"sweep\":%s,\"ring_labels\":%s,\"edge_dots\":%s,\"show_place\":%s,\"scheme\":%u,\n",
           s.facing, static_cast<long>(s.max_alt_ft), b(s.alt_colours),
           b(s.trails), b(s.symbols), s.plane_style, b(s.focus), b(s.idle_clock),
           b(s.idle_stats), b(s.climb_arrows), b(s.sweep), b(s.ring_labels), b(s.edge_dots), b(s.show_place),
           static_cast<unsigned>(s.scheme));
  p.printf("\"shift_x\":%d,\"shift_y\":%d,\"rotate_deg\":%d,", s.shift_x,
           s.shift_y, s.rotate_deg);
  p.printf("\"label_count\":%u,\"auto_info\":%u,\"short_labels\":%s,"
           "\"text_scale\":%u,\"medium_airports\":%s,\"routes\":%s,\n",
           s.label_count, s.auto_info, b(s.short_labels), s.text_scale,
           b(s.medium_airports), b(s.routes));
  p.printf("\"mil\":%s,\"mil_flash\":%s,\"alert_pulse\":%s,\"emergency\":%s,\"overhead\":%u,"
           "\"watch\":%s,\"watchlist\":",
           b(s.mil), b(s.mil_flash), b(s.alert_pulse), b(s.emergency), s.overhead_km, b(s.watch));
  p.jsonString(s.watchlist);
  p.printf(",\n\"night\":%s,\"night_start\":%u,\"night_end\":%u,"
           "\"brightness\":%u,\"night_dim\":%u,\"night_sun\":%s,\"tz_custom\":",
           b(s.night), s.night_start, s.night_end, s.brightness, s.night_dim,
           b(s.night_sun));
  p.jsonString(s.tz);
  p.printf(",\n\"messages\":%s,\"backup_sources\":%s,\"nightly_restart\":%s,"
           "\"restart_hour\":%u,\"updates\":%u,\"alt_unit\":%u,"
           "\"speed_unit\":%u\n}\n",
           b(s.messages), b(s.backup_sources), b(s.nightly_restart),
           s.restart_hour, s.updates, s.alt_unit, s.speed_unit);
  p.end();
}

void handleReboot() {
  if (refuseCrossSite(*s_server)) return;
  s_server->send(200, "text/html",
                 "<meta http-equiv=refresh content='8;url=/radar'>"
                 "<body style='background:#04101c;color:#e6f1f8;font-family:"
                 "sans-serif;text-align:center;padding-top:3em'>"
                 "Restarting&hellip;</body>");
  delay(500);
  ESP.restart();
}

// ------------------------------------------------------------ spotted log ---

void handleLog() {
  if (refuseBadHost(*s_server)) return;
  static services::stats::LogEntry rows[services::stats::kLogSize];
  const size_t n = services::stats::copyLog(rows, services::stats::kLogSize);
  const bool miles = ui::radar::useMiles();
  Page p(*s_server);
  p.begin();
  p.raw(kHead);
  p.raw("<section><h2>Spotted log</h2><p class=hint>The last 50 aircraft, "
        "newest first, with their closest point to you. Kept through restarts; cleared if the power is cut."
        "</p><table><tr><th>Time</th><th>Flight</th><th>Type</th><th>Route</th>"
        "<th>Closest</th></tr>");
  for (size_t i = 0; i < n; ++i) {
    const services::stats::LogEntry& e = rows[i];
    char when[8] = "&ndash;";
    if (e.first_seen != 0) {
      struct tm t;
      localtime_r(&e.first_seen, &t);
      strftime(when, sizeof(when), "%H:%M", &t);
    }
    char alt[40] = "";
    if (e.alt_at_closest_ft != INT32_MIN) {
      char a[12];
      ui::radar::formatAltitude(false, true, e.alt_at_closest_ft, a, sizeof(a));
      snprintf(alt, sizeof(alt), "<br><small>%s</small>", a);
    }
    p.printf("<tr><td>%s</td><td>", when);
    p.text(e.callsign);
    if (e.military) p.raw("<span class='tag mil'>MIL</span>");
    if (e.watched) p.raw("<span class='tag wat'>WATCH</span>");
    p.raw("</td><td>");
    p.text(e.type);
    p.raw("</td><td>");
    p.text(e.route);
    p.printf("</td><td>%.1f %s%s</td></tr>",
             miles ? e.closest_km / 1.609344f : e.closest_km,
             miles ? "mi" : "km", alt);
  }
  if (n == 0) p.raw("<tr><td colspan=5>Nothing yet.</td></tr>");
  p.raw("</table></section><div class=bar2><a class='btn ghost' href=/radar>"
        "Back to settings</a></div></main></body></html>");
  p.end();
}

// -------------------------------------------------------------- live view ---

constexpr char kLivePage[] = R"HTML(
<section><h2>Live view</h2><p class=hint id=info>Loading&hellip;</p>
<canvas id=c width=600 height=600 style="width:100%;aspect-ratio:1;display:block"></canvas></section>
<div class=bar2><a class='btn ghost' href=/radar>Back to settings</a></div></main>
<script>
const c=document.getElementById('c'),g=c.getContext('2d'),info=document.getElementById('info');
const col={n:'#ff4040',m:'#b4ff3c',e:'#ff4040',w:'#ff4fd8'};
function altCol(a){if(a==null)return'#ff4040';const b=[[1000,'#ff7a2a'],[5000,'#ffb020'],[10000,'#f0e050'],[20000,'#32d26a'],[30000,'#5ac8ff']];for(const[t,k]of b)if(a<t)return k;return'#b48cff'}
function draw(d){
 const W=c.width,R=W/2-30,cx=W/2,cy=W/2,s=R/d.outer_km;
 g.fillStyle='#000';g.fillRect(0,0,W,W);
 g.strokeStyle='#16405a';g.lineWidth=2;
 for(let i=1;i<=4;i++){g.beginPath();g.arc(cx,cy,R*i/4,0,7);g.stroke()}
 g.beginPath();g.moveTo(cx-R,cy);g.lineTo(cx+R,cy);g.moveTo(cx,cy-R);g.lineTo(cx,cy+R);g.stroke();
 g.fillStyle='#fff';g.font='bold 22px system-ui';g.textAlign='center';g.textBaseline='middle';
 g.fillText('N',cx,14);g.fillText('S',cx,W-14);g.fillText('E',W-14,cy);g.fillText('W',14,cy);
 g.fillStyle='#8aa4b8';g.font='16px system-ui';g.fillText(d.ring_label,cx+R*0.75,cy-12);
 g.fillStyle='#fff';g.beginPath();g.arc(cx,cy,4,0,7);g.fill();
 for(const a of d.ac){
  const x=cx+a.e*s,y=cy-a.n*s;
  if(Math.hypot(x-cx,y-cy)>R+20)continue;
  const k=a.f=='n'?(d.alt_colours?altCol(a.alt):col.n):col[a.f];
  g.save();g.translate(x,y);g.rotate(a.trk*Math.PI/180);
  g.fillStyle=k;g.beginPath();g.moveTo(0,-11);g.lineTo(7,7);g.lineTo(-7,7);g.closePath();g.fill();g.restore();
  g.textAlign=x<cx?'left':'right';const tx=x<cx?x+14:x-14;
  g.fillStyle=a.f=='n'?'#fff':k;g.font='bold 15px system-ui';g.fillText(a.cs,tx,y-9);
  g.fillStyle='#8aa4b8';g.font='13px system-ui';
  g.fillText((a.alt!=null?a.alt+' ft':'')+(a.rt?'  '+a.rt:''),tx,y+8);
 }
 info.textContent=d.stale?'No fresh aircraft data for '+d.age_s+' s, so the screen shows the clock. Check the radar\u2019s WiFi and feed.':d.ac.length+' aircraft · updates every 2 s · last data '+(d.age_s<0?'not yet':d.age_s+' s ago')+' · north at the top';
}
async function tick(){try{const r=await fetch('/radar/data.json',{cache:'no-store'});draw(await r.json())}catch(e){info.textContent='Waiting for the radar…'}setTimeout(tick,2000)}
tick();
</script></body></html>)HTML";

void handleLive() {
  if (refuseBadHost(*s_server)) return;
  Page p(*s_server);
  p.begin();
  p.raw(kHead);
  p.raw(kLivePage);
  p.end();
}

// Callsigns come from the internet: keep only characters that can't break
// the JSON (or anything that reads it).
void cleanText(const char* in, char* out, size_t len) {
  size_t j = 0;
  for (size_t i = 0; in[i] != '\0' && j + 1 < len; ++i) {
    const char c = in[i];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
        (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '>') {
      out[j++] = c;
    }
  }
  out[j] = '\0';
}

void handleData() {
  if (refuseBadHost(*s_server)) return;
  services::adsb::Aircraft* planes = services::adsb::loopScratch();
  unsigned long base_ms = 0;
  const size_t n = services::adsb::snapshotAircraft(
      planes, services::adsb::kMaxAircraft, &base_ms);
  const ui::radar::Settings& opts = ui::radar::settings();
  const float clat = static_cast<float>(services::location::lat());
  const float clon = static_cast<float>(services::location::lon());
  const float lon_scale = 111.0f * cosf(clat * 0.01745329f);
  const float since_h =
      base_ms == 0 ? 0.0f : static_cast<float>(millis() - base_ms) / 3600000.0f;

  char ring[12];
  ui::radar::formatCurrentRing3Label(ring, sizeof(ring));
  // Seconds since the last successful fetch (-1 = none yet). Past stale_s the
  // screen shows the clock instead of planes, so the live view must too.
  const long age_s =
      base_ms == 0 ? -1L : static_cast<long>((millis() - base_ms) / 1000UL);
  const bool stale = age_s >= 0 && static_cast<unsigned long>(age_s) * 1000UL >
                                       config::kAdsbStaleAfterMs;
  Page p(*s_server);
  p.begin("application/json");
  p.printf("{\"outer_km\":%.2f,\"ring_label\":\"%s\",\"alt_colours\":%s,"
           "\"age_s\":%ld,\"stale\":%s,\"ac\":[",
           ui::radar::rangeCurrent().outer_km, ring,
           opts.alt_colours ? "true" : "false", age_s, stale ? "true" : "false");
  for (size_t i = 0; i < (stale ? 0 : n); ++i) {
    const services::adsb::Aircraft& a = planes[i];
    // Dead-reckon to "now" like the screen does.
    const float d_km = a.gs_knots * 1.852f * (since_h + a.pos_age_ms / 3600000.0f);
    const float trk = a.track_deg * 0.01745329f;
    const float n_km = (a.lat - clat) * 111.0f + d_km * cosf(trk);
    const float e_km = (a.lon - clon) * lon_scale + d_km * sinf(trk);
    const char flag = (a.emergency && opts.emergency) ? 'e'
                      : a.watched
                          ? 'w'
                      : (a.military && opts.mil) ? 'm'
                                                 : 'n';
    char route[12] = "";
    if (opts.routes && a.has_flight) {
      services::routes::cachedRoute(a.callsign, route, sizeof(route));
    }
    char cs[sizeof(a.callsign)];
    cleanText(a.callsign, cs, sizeof(cs));
    char rt[sizeof(route)];
    cleanText(route, rt, sizeof(rt));
    char alt[16] = "null";
    if (a.alt_known) snprintf(alt, sizeof(alt), "%ld", static_cast<long>(a.alt_ft));
    p.printf("%s{\"cs\":\"%s\",\"e\":%.2f,\"n\":%.2f,\"trk\":%d,\"alt\":%s,"
             "\"rt\":\"%s\",\"f\":\"%c\"}",
             i == 0 ? "" : ",", cs, e_km, n_km,
             static_cast<int>(lroundf(a.track_deg)), alt, rt, flag);
  }
  p.raw("]}");
  p.end();
}

// ---------------------------------------------------------------- message ---

void handleMessage() {
  WebServer& srv = *s_server;
  if (refuseCrossSite(srv)) return;
  if (!srv.hasArg("text")) {
    srv.send(400, "application/json", "{\"ok\":false,\"error\":\"text missing\"}");
    return;
  }
  if (!ui::radar::settings().messages) {
    srv.send(403, "application/json",
             "{\"ok\":false,\"error\":\"messages are turned off\"}");
    return;
  }
  const long secs = argLong(srv, "seconds", 20);
  services::remote::showMessage(srv.arg("text").c_str(),
                                static_cast<unsigned>(secs > 0 ? secs : 20));
  srv.send(200, "application/json", "{\"ok\":true}");
}

// ------------------------------------------------------------- OTA guard ---

/**
 * Sits in front of WiFiManager's /update and /u handlers and refuses them
 * while browser updates are switched off in settings.
 */
class OtaGuard : public RequestHandler {
 public:
  bool canHandle(HTTPMethod, String uri) override {
    return !otaOpen() && (uri == "/update" || uri == "/u");
  }
  bool canUpload(String) override { return false; }
  bool handle(WebServer& server, HTTPMethod, String) override {
    server.send(403, "text/html",
                "<body style='font-family:sans-serif'>Firmware updates from the "
                "browser are turned off. Turn them on under System on the "
                "<a href=/radar>radar settings page</a>.</body>");
    return true;
  }
};

// WiFiManager's own pages that change something (save WiFi, restart, erase)
// get the same checks. Our handlers are registered before WiFiManager's, so
// this sees those requests first; allowed ones are passed on to the next
// handler that wants them.
class PortalGuard : public RequestHandler {
 public:
  bool canHandle(HTTPMethod, String uri) override {
    return uri == "/wifisave" || uri == "/paramsave" || uri == "/restart" ||
           uri == "/exit" || uri == "/close" || uri == "/erase";
  }
  bool handle(WebServer& server, HTTPMethod method, String uri) override {
    if (refuseCrossSite(server)) return true;
    for (RequestHandler* h = next(); h != nullptr; h = h->next()) {
      if (h->canHandle(method, uri)) return h->handle(server, method, uri);
    }
    return false;
  }
};

bool otaOpen() {
  if (!ui::radar::settings().ota) return false;
  if (millis() - s_ota_opened_ms < kOtaWindowMs) return true;
  ui::radar::Settings s = ui::radar::settingsCopy();
  s.ota = false;
  ui::radar::saveSettings(s);
  Serial.println("Settings: browser updates switched off (time was up)");
  return false;
}

}  // namespace

void registerRoutes(WebServer& server) {
  s_server = &server;
  // The window never survives a restart: start closed.
  if (ui::radar::settings().ota) {
    ui::radar::Settings s = ui::radar::settingsCopy();
    s.ota = false;
    ui::radar::saveSettings(s);
  }
  static const char* kHeaders[] = {"Origin", "Referer"};
  server.collectHeaders(kHeaders, 2);  // for refuseCrossSite
  server.on("/radar", HTTP_GET, handleGet);
  server.on("/radar", HTTP_POST, handlePost);
  server.on("/radar/reboot", HTTP_POST, handleReboot);
  server.on("/radar/log", HTTP_GET, handleLog);
  server.on("/radar/live", HTTP_GET, handleLive);
  server.on("/radar/data.json", HTTP_GET, handleData);
  server.on("/radar/backup.json", HTTP_GET, handleBackup);
  server.on("/radar/update/check", HTTP_POST, handleUpdateCheck);
  server.on("/radar/update/install", HTTP_POST, handleUpdateInstall);
  server.on("/radar/message", handleMessage);  // GET or POST
  server.addHandler(new OtaGuard());  // WebServer frees it with the server
  server.addHandler(new PortalGuard());
}

}  // namespace services::settings_page
