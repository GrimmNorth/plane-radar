#include "services/wifi_setup.h"

#include <WiFi.h>
#include <WiFiManager.h>

#include <cstdio>
#include <cstring>

#include <Preferences.h>
#include <esp_system.h>
#include <esp_wifi.h>

#ifdef WM_MDNS
#include <ESPmDNS.h>
#endif

#include "config.h"
#include "services/map_picker.h"
#include "services/radar_location.h"
#include "services/settings_page.h"
#include "ui/radar_display.h"
#include "ui/radar_options.h"
#include "ui/radar_range.h"
#include "ui/status_screens.h"

portMUX_TYPE s_boot_mux = portMUX_INITIALIZER_UNLOCKED;
volatile bool s_boot_tap_pending = false;
volatile bool s_boot_hold_pending = false;  // held ~1-3 s, then let go
volatile bool s_boot_addr_pending = false;  // held ~3-10 s, then let go (show the IP)
volatile bool s_boot_is_down = false;
volatile unsigned long s_boot_down_ms = 0;
bool s_long_press_handled = false;
bool s_boot_interrupt_attached = false;

// BOOT or the optional external button: either one counts as "the button".
// Always inlined: it is used from the interrupt handler, which lives in IRAM,
// and a separate IRAM copy can't reach its constants at link time.
inline __attribute__((always_inline)) bool anyButtonDown() {
  return digitalRead(config::kBootPin) == LOW ||
         digitalRead(config::kExtButtonPin) == LOW;
}

void IRAM_ATTR onBootButtonIsr() {
  const bool down = anyButtonDown();
  const unsigned long now = millis();
  portENTER_CRITICAL_ISR(&s_boot_mux);
  if (down) {
    s_boot_is_down = true;
    s_boot_down_ms = now;
  } else if (s_boot_is_down) {
    const unsigned long held = now - s_boot_down_ms;
    if (held >= config::kBootTapMinMs && held < config::kBootInfoHoldMs) {
      s_boot_tap_pending = true;
    } else if (held >= config::kBootInfoHoldMs &&
               held < config::kBootInfoMaxMs) {
      s_boot_hold_pending = true;
    } else if (held >= config::kBootInfoMaxMs &&
               held < config::kBootAddrMaxMs) {
      s_boot_addr_pending = true;
    }
    s_boot_is_down = false;
  }
  portEXIT_CRITICAL_ISR(&s_boot_mux);
}

void initBootButton() {
  pinMode(config::kBootPin, INPUT_PULLUP);
  pinMode(config::kExtButtonPin, INPUT_PULLUP);
  if (s_boot_interrupt_attached) {
    return;
  }
  attachInterrupt(digitalPinToInterrupt(static_cast<uint8_t>(config::kBootPin)),
                  onBootButtonIsr, CHANGE);
  attachInterrupt(
      digitalPinToInterrupt(static_cast<uint8_t>(config::kExtButtonPin)),
      onBootButtonIsr, CHANGE);
  s_boot_interrupt_attached = true;
}

namespace {

/** Separate from planeradar prefs (rangeInit) to avoid NVS handle conflicts. */
constexpr char kWifiPrefsNamespace[] = "wifi";
constexpr char kPrefsForcePortalKey[] = "portal";

bool s_force_config_portal = false;
WiFiManager s_wm;
bool s_wm_configured = false;

void ensureWifiManager();
void startLanWebPortal();
void stopLanWebPortal();
bool wifiLinkUp();

constexpr int kCoordParamLen = 20;
constexpr char kCoordInputAttrs[] =
    " type=\"number\" step=\"0.000001\"";

// Where the radar is centred: a short explanation, the two fields, and a map
// to tap instead of typing (the map loads in your browser, so it needs the
// phone or computer to have internet).
WiFiManagerParameter s_param_loc_hint(
    "<h3>Location</h3><p class='hint'>Where the radar is centred. Tap "
    "<b>Pick on a map</b> and tap your spot, or type the coordinates. The "
    "map needs internet: on the radar's own setup network, set it later "
    "from Radar settings.</p>");
WiFiManagerParameter s_param_lat("radar_lat", "Latitude", "0", kCoordParamLen,
                                 kCoordInputAttrs);
WiFiManagerParameter s_param_lon("radar_lon", "Longitude", "0", kCoordParamLen,
                                 kCoordInputAttrs);
WiFiManagerParameter s_param_map_btn(
    "<br/><button type='button' class='ghost' id='mapbtn' "
    "data-lat='#radar_lat' data-lon='#radar_lon'>Pick on a map</button>");
WiFiManagerParameter s_param_map_tail(services::map_picker::kTail);

void refreshPortalParamValues() {
  char lat_buf[kCoordParamLen + 1];
  char lon_buf[kCoordParamLen + 1];
  snprintf(lat_buf, sizeof(lat_buf), "%.6f", services::location::lat());
  snprintf(lon_buf, sizeof(lon_buf), "%.6f", services::location::lon());
  s_param_lat.setValue(lat_buf, kCoordParamLen);
  s_param_lon.setValue(lon_buf, kCoordParamLen);
}

void onPortalParamsSaved() {
  if (!services::location::saveFromStrings(s_param_lat.getValue(),
                                           s_param_lon.getValue())) {
    Serial.println("Invalid lat/lon in portal — keeping previous location");
  }
  refreshPortalParamValues();
}

// Only the location sits on the WiFi page (needed on first setup); every
// other option is on the radar settings page (/radar).
WiFiManagerParameter s_param_more(
    "<p style='margin:14px 0 4px'>More options (range, display, alerts, "
    "night mode, Home Assistant) are on the <a href='/radar'>radar settings "
    "page</a>.</p>");

void attachPortalParams(WiFiManager& wm) {
  refreshPortalParamValues();
  wm.addParameter(&s_param_loc_hint);
  wm.addParameter(&s_param_lat);
  wm.addParameter(&s_param_lon);
  wm.addParameter(&s_param_map_btn);
  wm.addParameter(&s_param_map_tail);
  wm.addParameter(&s_param_more);
  wm.setSaveParamsCallback(onPortalParamsSaved);
}

void markForceConfigPortal() {
  s_force_config_portal = true;
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, false)) {
    return;
  }
  prefs.putBool(kPrefsForcePortalKey, true);
  prefs.end();
}

bool consumeForceConfigPortal() {
  if (s_force_config_portal) {
    s_force_config_portal = false;
    Preferences prefs;
    if (prefs.begin(kWifiPrefsNamespace, false)) {
      prefs.remove(kPrefsForcePortalKey);
      prefs.end();
    }
    return true;
  }

  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  if (!pending) {
    return false;
  }

  if (prefs.begin(kWifiPrefsNamespace, false)) {
    prefs.remove(kPrefsForcePortalKey);
    prefs.end();
  }
  return true;
}

bool storedWifiCredentials() {
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }

  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) {
    return false;
  }
  return conf.sta.ssid[0] != '\0';
}

void eraseWifiCredentials() {
  stopLanWebPortal();
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_OFF);
  delay(100);

  ensureWifiManager();
  WiFi.persistent(true);
  s_wm.resetSettings();
  s_wm.erase();
  WiFi.disconnect(true, true);
  WiFi.persistent(false);

  WiFi.mode(WIFI_OFF);
  delay(100);
}

void resetWifiCredentials() {
  markForceConfigPortal();
  eraseWifiCredentials();
  services::location::clear();
  ui::radar::unitsReset();
  ui::radar::optionsReset();
  Serial.println("WiFi credentials, location, and units cleared");
}

// Full transmit power: the DevKit's regulator copes (the original Super Mini
// board needed 8.5 dBm to avoid brownouts), and a stronger signal makes
// fetches and updates more reliable.
constexpr wifi_power_t kTxPower = WIFI_POWER_19_5dBm;

void onConfigPortalApStarted(WiFiManager*) {
  WiFi.setTxPower(kTxPower);
  statusScreenPortal();
#ifdef WM_MDNS
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Setup portal: http://%s.local (or http://%s)\n",
                  config::kPortalHostname, config::kPortalIp);
  } else {
    Serial.printf("Setup portal: http://%s (mDNS unavailable)\n", config::kPortalIp);
  }
#else
  Serial.printf("Setup portal: http://%s\n", config::kPortalIp);
#endif
}

bool wifiLinkUp() {
  return WiFi.status() == WL_CONNECTED &&
         WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

// The setup pages in the same look as the radar settings page (dark, green
// accent). This comes after WiFiManager's own style block, so it overrides it.
constexpr char kPortalCss[] = R"HTML(<link rel=icon href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'%3E%3Ccircle cx='32' cy='32' r='30' fill='%2304101c' stroke='%2332d26a' stroke-width='4'/%3E%3Cpath d='M32 32L32 5A27 27 0 0 1 59 32Z' fill='%2332d26a' fill-opacity='.4'/%3E%3Ccircle cx='32' cy='32' r='4' fill='%2300ff33'/%3E%3C/svg%3E"><meta name=theme-color content=#04101c><style>
body{background:#04101c;color:#e6f1f8;font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
.wrap{max-width:560px;padding:6px 14px 30px}
h1{font-size:22px;color:#e6f1f8;margin:14px 0 4px}
h3{font-size:15px;text-transform:uppercase;letter-spacing:.08em;color:#32d26a;margin:14px 0 6px}
a{color:#32d26a}
label{display:block;margin-top:8px;font-size:13px;color:#8aa4b8}
.hint{color:#8aa4b8;font-size:13px;margin:4px 0 8px}
input{background:#061524;color:#e6f1f8;border:1px solid #16405a;border-radius:9px;padding:10px;font-size:16px}
input[type=checkbox]{width:auto;accent-color:#32d26a}
button,input[type=submit],input[type=button]{background:#32d26a;color:#002810;font-weight:700;font-size:16px;line-height:1.4;padding:13px;border-radius:11px}
button.ghost{background:transparent;color:#e6f1f8;border:1px solid #16405a;font-weight:500}
hr{border:0;border-top:1px solid #16405a;margin:16px 0}
.msg{background:#0b1d2e;color:#e6f1f8;border:1px solid #16405a;border-left-width:15px;border-radius:11px}
.msg.S{border-left-color:#32d26a}.msg.D,.msg.P{border-left-color:#ffb020}
.q{filter:invert(.85)}
dt{color:#8aa4b8}
</style>)HTML";

void ensureWifiManager() {
  if (s_wm_configured) {
    return;
  }
  s_wm.setConfigPortalTimeout(config::kWifiPortalTimeoutSec);
  s_wm.setAPStaticIPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1),
                           IPAddress(255, 255, 255, 0));
  s_wm.setHostname(config::kPortalHostname);
  s_wm.setTitle(String("Plane Radar v") + config::kFirmwareVersion);
  s_wm.setCustomHeadElement(kPortalCss);
  s_wm.setAPCallback(onConfigPortalApStarted);
  // Radar settings live on their own page (/radar); the menu button links
  // to it and the route is added whenever WiFiManager (re)creates its server.
  s_wm.setCustomMenuHTML(
      "<form action='/radar' method='get'><button>Radar settings</button>"
      "</form><br/>\n");
  static const char* kMenu[] = {"custom", "wifi", "info", "exit", "sep",
                                "update"};
  s_wm.setMenu(kMenu, sizeof(kMenu) / sizeof(kMenu[0]));
  s_wm.setWebServerCallback(
      []() { services::settings_page::registerRoutes(*s_wm.server); });
  attachPortalParams(s_wm);
  s_wm_configured = true;
}

void startLanWebPortal() {
  if (!wifiLinkUp() || s_wm.getWebPortalActive() ||
      s_wm.getConfigPortalActive()) {
    return;
  }
  refreshPortalParamValues();
  WiFi.mode(WIFI_STA);
  s_wm.setConfigPortalBlocking(false);
#ifdef WM_MDNS
  MDNS.end();
  if (MDNS.begin(config::kPortalHostname)) {
    MDNS.addService("http", "tcp", 80);
  }
#endif
  s_wm.startWebPortal();
  Serial.printf("Settings: http://%s.local/radar or http://%s/radar\n",
                config::kPortalHostname, WiFi.localIP().toString().c_str());
}

void stopLanWebPortal() {
  if (!s_wm.getWebPortalActive()) {
    return;
  }
  s_wm.stopWebPortal();
#ifdef WM_MDNS
  MDNS.end();
#endif
}

void prepareSta() {
  WiFi.setTxPower(kTxPower);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(WIFI_PS_NONE);
  WiFi.setAutoReconnect(true);
}

void startStaConnect(const String& ssid, const String& pass) {
  prepareSta();
  if (ssid.length() > 0) {
    WiFi.begin(ssid.c_str(), pass.c_str());
  } else {
    WiFi.begin();
  }
}

bool waitForLinkWithUi(const char* ssid_for_ui, unsigned long attempt_ms) {
  const unsigned long deadline = millis() + attempt_ms;
  while (millis() < deadline) {
    if (wifiLinkUp()) {
      return true;
    }
    bootButtonPollLongPress();
    statusScreenConnectingTick();
    delay(config::kWifiConnectingFrameMs);
  }
  return wifiLinkUp();
}

bool tryConnectWithUi(const String& ssid, const String& pass, bool show_ui) {
  if (wifiLinkUp()) {
    return true;
  }

  const char* ui_ssid = ssid.length() > 0 ? ssid.c_str() : "network";
  if (show_ui) {
    statusScreenConnectingBegin(ui_ssid);
  }

  for (uint8_t attempt = 1; attempt <= config::kWifiConnectAttempts; ++attempt) {
    if (attempt > 1) {
      Serial.printf("WiFi connect retry %u/%u\n", attempt,
                    config::kWifiConnectAttempts);
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      delay(400);
    }

    startStaConnect(ssid, pass);

    if (waitForLinkWithUi(ui_ssid, config::kWifiConnectAttemptMs)) {
      return true;
    }
  }

  return false;
}

bool connectSavedNetwork(bool show_ui) {
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }

  wifi_config_t conf = {};
  if (esp_wifi_get_config(WIFI_IF_STA, &conf) != ESP_OK) {
    return false;
  }

  if (conf.sta.ssid[0] == '\0') {
    return false;
  }

  // ESP-IDF stores the SSID in a fixed 32-byte field. A maximum-length
  // SSID has no room for a trailing NUL, so copy it to a larger buffer
  // and explicitly terminate it before constructing an Arduino String.
  char ssid_buf[sizeof(conf.sta.ssid) + 1] = {};
  memcpy(ssid_buf, conf.sta.ssid, sizeof(conf.sta.ssid));
  ssid_buf[sizeof(conf.sta.ssid)] = '\0';

  char pass_buf[sizeof(conf.sta.password) + 1] = {};
  memcpy(pass_buf, conf.sta.password, sizeof(conf.sta.password));
  pass_buf[sizeof(conf.sta.password)] = '\0';

  const String ssid(ssid_buf);
  const String pass(pass_buf);

  return tryConnectWithUi(ssid, pass, show_ui);
}

bool openConfigPortal() {
  stopLanWebPortal();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(50);
  ui::radarDisplayWake();  // a quiet (dark) boot must still show setup
  statusScreenPortal();
  s_wm.setConfigPortalBlocking(false);
  s_wm.startConfigPortal(config::kPortalApName);
  while (s_wm.getConfigPortalActive()) {
    bootButtonPollLongPress();
    if (s_wm.process()) {
      return true;
    }
    delay(10);
  }
  return wifiLinkUp();
}

}  // namespace

bool wifiShowsSetupScreenOnBoot() {
  if (s_force_config_portal) {
    return true;
  }
  Preferences prefs;
  if (!prefs.begin(kWifiPrefsNamespace, true)) {
    return false;
  }
  const bool pending = prefs.getBool(kPrefsForcePortalKey, false);
  prefs.end();
  return pending;
}

bool wifiBootButtonPressed() {
  return anyButtonDown();
}

void bootButtonInit() { initBootButton(); }

bool bootButtonConsumeTap() {
  portENTER_CRITICAL(&s_boot_mux);
  const bool tap = s_boot_tap_pending;
  if (tap) {
    s_boot_tap_pending = false;
  }
  portEXIT_CRITICAL(&s_boot_mux);
  return tap;
}

bool bootButtonConsumeHold() {
  portENTER_CRITICAL(&s_boot_mux);
  const bool hold = s_boot_hold_pending;
  s_boot_hold_pending = false;
  portEXIT_CRITICAL(&s_boot_mux);
  return hold;
}

bool bootButtonConsumeAddrHold() {
  portENTER_CRITICAL(&s_boot_mux);
  const bool hold = s_boot_addr_pending;
  s_boot_addr_pending = false;
  portEXIT_CRITICAL(&s_boot_mux);
  return hold;
}

unsigned long bootButtonHeldMs() {
  portENTER_CRITICAL(&s_boot_mux);
  const bool down = s_boot_is_down;
  const unsigned long since = s_boot_down_ms;
  portEXIT_CRITICAL(&s_boot_mux);
  return down ? millis() - since : 0;
}

void bootButtonPollLongPress() {
  if (wifiBootButtonPressed()) {
    portENTER_CRITICAL(&s_boot_mux);
    if (!s_boot_is_down) {
      s_boot_is_down = true;
      s_boot_down_ms = millis();
    }
    const unsigned long down_ms = s_boot_down_ms;
    portEXIT_CRITICAL(&s_boot_mux);

    if (!s_long_press_handled &&
        millis() - down_ms >= config::kBootResetHoldMs) {
      s_long_press_handled = true;
      Serial.println("BOOT held — resetting WiFi");
      wifiResetCredentialsAndReboot();
    }
  } else {
    portENTER_CRITICAL(&s_boot_mux);
    s_boot_is_down = false;
    portEXIT_CRITICAL(&s_boot_mux);
    s_long_press_handled = false;
  }
}

void wifiResetCredentialsAndReboot() {
  resetWifiCredentials();
  statusScreenWifiReset();
  delay(800);
  esp_restart();
}

bool wifiReconnect() {
  initBootButton();
  Serial.println("WiFi reconnecting...");
  return connectSavedNetwork(true);
}

void wifiLoop() {
  ensureWifiManager();
  if (wifiLinkUp()) {
    if (!s_wm.getWebPortalActive() && !s_wm.getConfigPortalActive()) {
      startLanWebPortal();
    }
    if (s_wm.getWebPortalActive() || s_wm.getConfigPortalActive()) {
      bootButtonPollLongPress();
      s_wm.process();
    }
  } else {
    stopLanWebPortal();
  }
}

static bool s_portal_used_this_boot = false;
bool wifiPortalUsedThisBoot() { return s_portal_used_this_boot; }

bool wifiSetupConnect() {
  initBootButton();
  ensureWifiManager();

  const bool force_portal = consumeForceConfigPortal();
  WiFi.setAutoReconnect(false);

  if (force_portal) {
    eraseWifiCredentials();
    WiFi.mode(WIFI_OFF);
    delay(100);
  }

  if (force_portal) {
    Serial.println("Opening WiFi setup portal (after reset)");
    if (openConfigPortal() && wifiLinkUp()) {
    s_portal_used_this_boot = true;
      WiFi.setAutoReconnect(true);
      Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                    WiFi.localIP().toString().c_str());
      return true;
    }
    Serial.println("WiFi connection failed");
    statusScreenConnectFailed();
    return false;
  }

  Serial.println("Connecting to WiFi (portal opens if needed)...");

  if (wifiLinkUp()) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (storedWifiCredentials() && connectSavedNetwork(true)) {
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  if (storedWifiCredentials()) {
    Serial.println("Saved WiFi could not connect — opening setup portal");
  } else {
    Serial.println("No saved WiFi — opening setup portal");
  }

  if (openConfigPortal() && wifiLinkUp()) {
    s_portal_used_this_boot = true;
    WiFi.setAutoReconnect(true);
    Serial.printf("Connected: %s  IP %s\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str());
    return true;
  }

  Serial.println("WiFi connection failed");
  statusScreenConnectFailed();
  return false;
}
