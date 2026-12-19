#include "services/updater.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "config.h"
#include "services/adsb_client.h"
#include "services/remote.h"
#include "services/watchdog.h"
#include "ui/radar_options.h"

// The project's update public key, embedded from keys/update_public_key.pem
// (board_build.embed_txtfiles adds the terminating NUL).
extern "C" {
extern const char kUpdateKeyPem[] asm(
    "_binary_keys_update_public_key_pem_start");
}

// Arduino marks a new firmware as good at boot unless this says otherwise.
// We wait for proof that it works instead (markHealthy), so a broken update
// rolls back on its next restart.
extern "C" bool verifyRollbackLater() { return true; }

namespace services::updater {

namespace {

constexpr unsigned long kFirstCheckAfterMs = 2UL * 60UL * 1000UL;
constexpr unsigned long kCheckEveryMs = 24UL * 60UL * 60UL * 1000UL;
constexpr unsigned long kRetryAfterErrorMs = 60UL * 60UL * 1000UL;
constexpr int kTimeoutMs = 15000;
constexpr unsigned long kStallMs = 20000;
/** Secure connections need about this much memory in one piece (they work
 *  from ~32 KB; the radar usually has 50+ KB once other downloads finish). */
constexpr uint32_t kMinBlockBytes = 32000;
/** The firmware download opens one more secure connection, and the radar
 *  has often just used several: below ~48 KB in one piece that handshake can
 *  fail ("error -1"), so an install waits for a roomier moment. */
constexpr uint32_t kInstallBlockBytes = 48000;
/** Connection attempts for the firmware file, a pause apart. */
constexpr int kDownloadTries = 3;
constexpr unsigned long kDownloadRetryPauseMs = 2500;
/** If memory is short, keep waiting for it this long before giving up. */
constexpr unsigned long kMemoryWaitMs = 2UL * 60UL * 1000UL;

constexpr uint8_t kModeOff = 0;
constexpr uint8_t kModeAuto = 2;

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
Status s_status = {};
volatile bool s_check_requested = false;
volatile bool s_install_requested = false;
/** Automatic retries after a download that stopped partway. */
uint8_t s_cut_retries = 0;
constexpr uint8_t kMaxCutRetries = 2;
unsigned long s_next_check_ms = 0;  // 0 = first check not scheduled yet
unsigned long s_memory_wait_since = 0;
bool s_key_ok = false;
mbedtls_pk_context s_pk;

struct Manifest {
  char version[16];
  char file[64];
  uint32_t size;
  uint8_t sha256[32];
  bool has_notes;
  uint8_t notes_sha256[32];
};
Manifest s_found = {};

// "What's new" for the version found, once downloaded and checked against the
// signed manifest. Empty when there are none.
constexpr size_t kNotesMax = 600;
char s_notes[kNotesMax + 1] = "";
char s_notes_version[16] = "";


// Set just before restarting into new firmware; read by that firmware (or,
// if it fails, by the old one after the rollback). Survives esp_restart().
RTC_NOINIT_ATTR uint32_t s_rtc_magic;
RTC_NOINIT_ATTR char s_rtc_target[16];
constexpr uint32_t kRtcMagic = 0x55504454;  // "UPDT"

void setState(State st, const char* error = nullptr) {
  portENTER_CRITICAL(&s_mux);
  s_status.state = st;
  if (error != nullptr) {
    strncpy(s_status.error, error, sizeof(s_status.error) - 1);
    s_status.error[sizeof(s_status.error) - 1] = '\0';
  } else if (st != State::kError) {
    s_status.error[0] = '\0';
  }
  portEXIT_CRITICAL(&s_mux);
}

void setProgress(uint8_t pct) {
  portENTER_CRITICAL(&s_mux);
  s_status.progress = pct;
  portEXIT_CRITICAL(&s_mux);
}

// A newer version found by a check is remembered over restarts, so the start-up
// screen can say "Update available" before the next daily check.
constexpr const char* kPendingNamespace = "upd";
constexpr const char* kPendingKey = "pend";
char s_pending[16] = "";  // a newer version remembered from an earlier check

void savePending(const char* version) {
  Preferences prefs;
  if (!prefs.begin(kPendingNamespace, false)) return;
  if (version == nullptr || version[0] == '\0') {
    if (prefs.isKey(kPendingKey)) prefs.remove(kPendingKey);
  } else if (prefs.getString(kPendingKey, "") != version) {
    prefs.putString(kPendingKey, version);
  }
  prefs.end();
}

void fail(const char* why) {
  Serial.printf("update: %s\n", why);
  setState(State::kError, why);
  s_next_check_ms = millis() + kRetryAfterErrorMs;
  adsb::refreshNow();  // the download paused the plane feed: restart it now
}

/** "4.0.1" > "4.0"? Compares up to three dot-separated numbers. */
int compareVersions(const char* a, const char* b) {
  for (int i = 0; i < 3; ++i) {
    char* end_a = nullptr;
    char* end_b = nullptr;
    const long va = strtol(a, &end_a, 10);
    const long vb = strtol(b, &end_b, 10);
    if (va != vb) return va < vb ? -1 : 1;
    a = (*end_a == '.') ? end_a + 1 : end_a;
    b = (*end_b == '.') ? end_b + 1 : end_b;
  }
  return 0;
}

bool validVersion(const char* v) {
  if (*v < '0' || *v > '9') return false;
  for (; *v != '\0'; ++v) {
    if (!((*v >= '0' && *v <= '9') || *v == '.')) return false;
  }
  return true;
}

bool validFileName(const char* f) {
  if (*f == '\0' || *f == '.') return false;
  for (; *f != '\0'; ++f) {
    const char c = *f;
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
          (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) {
      return false;
    }
  }
  return true;
}

bool parseHex32(const char* hex, uint8_t out[32]) {
  if (strlen(hex) != 64) return false;
  for (int i = 0; i < 32; ++i) {
    char pair[3] = {hex[i * 2], hex[i * 2 + 1], '\0'};
    char* end = nullptr;
    const long v = strtol(pair, &end, 16);
    if (*end != '\0') return false;
    out[i] = static_cast<uint8_t>(v);
  }
  return true;
}

String updateUrl(const char* file) {
  String url = config::kUpdateBaseUrl;
  url += file;
  return url;
}

void beginHttp(HTTPClient& http, WiFiClientSecure& client) {
  // The connection isn't certificate-checked (like the aircraft feeds); the
  // signature check is what makes a download trustworthy.
  client.setInsecure();
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  http.setUserAgent(String("PlaneRadar/") + config::kFirmwareVersion);
}

/** GET a small file into buf. Returns the HTTP status (or <0), sets *len. */
int fetchSmall(const String& url, uint8_t* buf, size_t cap, size_t* len) {
  *len = 0;
  WiFiClientSecure client;
  HTTPClient http;
  beginHttp(http, client);
  if (!http.begin(client, url)) return -1;
  const int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return code;
  }
  const int size = http.getSize();
  if (size > static_cast<int>(cap)) {
    http.end();
    return -2;
  }
  WiFiClient* stream = http.getStreamPtr();
  unsigned long last = millis();
  while (*len < cap && (size < 0 || *len < static_cast<size_t>(size))) {
    const int avail = stream->available();
    if (avail > 0) {
      *len += stream->readBytes(buf + *len, std::min<size_t>(avail, cap - *len));
      last = millis();
    } else if (!http.connected() || millis() - last > kStallMs) {
      break;
    } else {
      delay(2);
    }
  }
  http.end();
  if (size >= 0 && *len != static_cast<size_t>(size)) return -3;
  return HTTP_CODE_OK;
}

/** Fetch notes.txt for `m` and keep it if its hash matches the manifest. */
void fetchNotes(const Manifest& m) {
  static uint8_t buf[kNotesMax + 1];
  size_t len = 0;
  if (fetchSmall(updateUrl(config::kUpdateNotes), buf, kNotesMax, &len) !=
      HTTP_CODE_OK || len == 0) {
    return;
  }
  uint8_t hash[32];
  if (mbedtls_sha256_ret(buf, len, hash, 0) != 0 ||
      memcmp(hash, m.notes_sha256, sizeof(hash)) != 0) {
    Serial.println("update: notes don't match the manifest, ignored");
    return;
  }
  buf[len] = '\0';
  portENTER_CRITICAL(&s_mux);
  memcpy(s_notes, buf, len + 1);
  strncpy(s_notes_version, m.version, sizeof(s_notes_version) - 1);
  portEXIT_CRITICAL(&s_mux);
}

bool verifySignature(const uint8_t* data, size_t len, const uint8_t* sig,
                     size_t sig_len) {
  uint8_t hash[32];
  if (mbedtls_sha256_ret(data, len, hash, 0) != 0) return false;
  return mbedtls_pk_verify(&s_pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig,
                           sig_len) == 0;
}

bool memoryOk() {
  const uint32_t block = ESP.getMaxAllocHeap();
  Serial.printf("update: largest free block %u KB\n",
                static_cast<unsigned>(block / 1024U));
  if (block >= kMinBlockBytes) return true;
  fail("Not enough free memory right now; will try again later");
  return false;
}

void check() {
  if (!memoryOk()) return;
  setState(State::kChecking);
  Serial.println("update: checking for a new version");

  // The published version's manifest.
  uint8_t manifest[384];
  size_t manifest_len = 0;
  int code = fetchSmall(updateUrl(config::kUpdateManifest), manifest,
                        sizeof(manifest) - 1, &manifest_len);
  if (code == HTTP_CODE_NOT_FOUND) {
    fail("No update published yet");
    return;
  }
  if (code != HTTP_CODE_OK) {
    char why[64];
    snprintf(why, sizeof(why), "Couldn't reach GitHub (error %d)", code);
    fail(why);
    return;
  }
  manifest[manifest_len] = '\0';

  JsonDocument doc;
  if (deserializeJson(doc, manifest, manifest_len)) {
    fail("The update's manifest is unreadable");
    return;
  }
  Manifest m = {};
  strncpy(m.version, doc["version"] | "", sizeof(m.version) - 1);
  strncpy(m.file, doc["file"] | "", sizeof(m.file) - 1);
  m.size = doc["size"] | 0UL;
  const char* sha = doc["sha256"] | "";
  m.has_notes = parseHex32(doc["notes_sha256"] | "", m.notes_sha256);
  if (!validVersion(m.version) || !validFileName(m.file) || m.size == 0 ||
      !parseHex32(sha, m.sha256)) {
    fail("The update's manifest is incomplete");
    return;
  }

  // Its signature. (If a new version is published between the two
  // downloads they won't match; the next check gets a matching pair.)
  uint8_t sig[160];
  size_t sig_len = 0;
  code = fetchSmall(updateUrl(config::kUpdateSignature), sig, sizeof(sig), &sig_len);
  if (code != HTTP_CODE_OK) {
    fail("The update has no signature");
    return;
  }
  if (!verifySignature(manifest, manifest_len, sig, sig_len)) {
    fail("The update's signature doesn't match: ignored");
    return;
  }

  portENTER_CRITICAL(&s_mux);
  strncpy(s_status.latest, m.version, sizeof(s_status.latest) - 1);
  s_status.checked_ms = millis() | 1UL;
  portEXIT_CRITICAL(&s_mux);
  s_next_check_ms = millis() + kCheckEveryMs;

  if (compareVersions(m.version, config::kFirmwareVersion) > 0) {
    s_found = m;
    Serial.printf("update: v%s available (signed)\n", m.version);
    if (m.has_notes && strcmp(s_notes_version, m.version) != 0) fetchNotes(m);
    savePending(m.version);
    strncpy(s_pending, m.version, sizeof(s_pending) - 1);
    setState(State::kAvailable);
  } else {
    Serial.printf("update: up to date (latest v%s)\n", m.version);
    savePending(nullptr);
    s_pending[0] = '\0';
    setState(State::kUpToDate);
  }
}

void install() {
  const Manifest m = s_found;
  if (!memoryOk()) return;
  const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
  if (slot == nullptr || m.size > slot->size) {
    fail("The new firmware doesn't fit");
    return;
  }

  // Connect first, and only then switch the screen to the download view:
  // drawing it while the secure connection is being set up would compete
  // for the same memory.
  Serial.printf("update: downloading v%s (%u bytes)\n", m.version,
                static_cast<unsigned>(m.size));
  WiFiClientSecure client;
  HTTPClient http;
  int code = -1;
  for (int attempt = 1; attempt <= kDownloadTries; ++attempt) {
    beginHttp(http, client);
    if (!http.begin(client, updateUrl(m.file))) {
      fail("Couldn't start the download");
      return;
    }
    code = http.GET();
    if (code == HTTP_CODE_OK && http.getSize() == static_cast<int>(m.size)) break;
    Serial.printf("update: try %d of %d: status %d, largest block %u KB\n", attempt,
                  kDownloadTries, code,
                  static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
    http.end();
    client.stop();
    if (code > 0 || attempt == kDownloadTries) break;  // a real answer won't change
    delay(kDownloadRetryPauseMs);
  }
  if (code != HTTP_CODE_OK || http.getSize() != static_cast<int>(m.size)) {
    http.end();
    char why[64];
    snprintf(why, sizeof(why), "Download failed (error %d)", code);
    fail(why);
    return;
  }
  setState(State::kDownloading);
  setProgress(0);
  char msg[40];
  snprintf(msg, sizeof(msg), "Updating to v%s", m.version);
  remote::showSystemMessage(msg, 60);
  if (!Update.begin(m.size, U_FLASH)) {
    http.end();
    fail("Couldn't prepare the spare firmware slot");
    return;
  }

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts_ret(&sha, 0);
  static uint8_t buf[2048];
  WiFiClient* stream = http.getStreamPtr();
  uint32_t received = 0;
  uint8_t last_pct = 0;
  unsigned long last_data = millis();
  bool ok = true;
  while (received < m.size) {
    const int avail = stream->available();
    if (avail <= 0) {
      if (!http.connected() || millis() - last_data > kStallMs) {
        ok = false;
        break;
      }
      delay(2);
      continue;
    }
    const size_t want =
        std::min<size_t>(std::min<size_t>(avail, sizeof(buf)), m.size - received);
    const size_t n = stream->readBytes(buf, want);
    if (n == 0) continue;
    last_data = millis();
    mbedtls_sha256_update_ret(&sha, buf, n);
    if (Update.write(buf, n) != n) {
      ok = false;
      break;
    }
    received += n;
    const uint8_t pct = static_cast<uint8_t>(
        (static_cast<uint64_t>(received) * 100U) / m.size);
    if (pct / 10 != last_pct / 10) {
      snprintf(msg, sizeof(msg), "Updating %u%%", static_cast<unsigned>(pct));
      remote::showSystemMessage(msg, 60);
    }
    last_pct = pct;
    setProgress(pct);
  }
  const bool was_connected = http.connected();
  http.end();

  uint8_t hash[32];
  mbedtls_sha256_finish_ret(&sha, hash);
  mbedtls_sha256_free(&sha);

  if (!ok || received != m.size) {
    Serial.printf("update: stopped at %lu of %lu bytes, %lu ms since data, "
                  "connected=%d, wifi %d dBm, free heap %lu\n",
                  static_cast<unsigned long>(received),
                  static_cast<unsigned long>(m.size),
                  static_cast<unsigned long>(millis() - last_data),
                  was_connected ? 1 : 0, WiFi.RSSI(),
                  static_cast<unsigned long>(ESP.getFreeHeap()));
    Update.abort();
    if (s_cut_retries < kMaxCutRetries) {
      // A weak signal or a busy moment: try again from the start.
      ++s_cut_retries;
      Serial.printf("update: download cut short, retry %u of %u\n",
                    static_cast<unsigned>(s_cut_retries),
                    static_cast<unsigned>(kMaxCutRetries));
      remote::showSystemMessage("Retrying update", 10);
      setState(State::kAvailable);
      adsb::refreshNow();
      s_install_requested = true;
      return;
    }
    remote::showSystemMessage("Update failed", 10);
    fail("The download was cut short");
    return;
  }
  if (memcmp(hash, m.sha256, sizeof(hash)) != 0) {
    Update.abort();
    remote::showSystemMessage("Update failed", 10);
    fail("The download doesn't match the signed update: discarded");
    return;
  }
  if (!Update.end()) {
    remote::showSystemMessage("Update failed", 10);
    fail("Couldn't switch to the new firmware");
    return;
  }

  setState(State::kRestarting);
  Serial.printf("update: v%s installed, restarting\n", m.version);
  remote::showSystemMessage("Update installed, restarting", 10);
  s_rtc_magic = kRtcMagic;
  strncpy(s_rtc_target, m.version, sizeof(s_rtc_target) - 1);
  s_rtc_target[sizeof(s_rtc_target) - 1] = '\0';
  delay(1500);  // let the screen show it
  watchdog::restartForUpdate();
}

}  // namespace

void init() {
  s_status.state = State::kIdle;
  if (s_rtc_magic == kRtcMagic) {
    s_rtc_target[sizeof(s_rtc_target) - 1] = '\0';
    if (strcmp(s_rtc_target, config::kFirmwareVersion) == 0) {
      Serial.printf("update: now running v%s\n", config::kFirmwareVersion);
    } else {
      s_status.rolled_back = true;
      Serial.printf("update: v%s didn't start; back on v%s\n", s_rtc_target,
                    config::kFirmwareVersion);
    }
    s_rtc_magic = 0;
  }

  // A newer version found before the last restart (cleared once it's installed).
  {
    Preferences prefs;
    if (prefs.begin(kPendingNamespace, false)) {
      const String v = prefs.getString(kPendingKey, "");
      if (v.length() > 0 && v.length() < sizeof(s_pending) &&
          compareVersions(v.c_str(), config::kFirmwareVersion) > 0) {
        strncpy(s_pending, v.c_str(), sizeof(s_pending) - 1);
      } else if (prefs.isKey(kPendingKey)) {
        prefs.remove(kPendingKey);
      }
      prefs.end();
    }
  }

  mbedtls_pk_init(&s_pk);
  const size_t key_len = strlen(kUpdateKeyPem);
  s_key_ok = strstr(kUpdateKeyPem, "BEGIN PUBLIC KEY") != nullptr &&
             mbedtls_pk_parse_public_key(
                 &s_pk, reinterpret_cast<const unsigned char*>(kUpdateKeyPem),
                 key_len + 1) == 0 &&
             mbedtls_pk_can_do(&s_pk, MBEDTLS_PK_ECKEY);
  if (!s_key_ok) {
    Serial.println("update: no update key in this build; GitHub updates off");
    s_status.state = State::kDisabled;
  }
}

void loop() {
  if (!s_key_ok) return;
  const uint8_t mode = ui::radar::settings().updates;
  if (mode == kModeOff) {
    s_check_requested = false;
    s_install_requested = false;
    if (status().state != State::kDisabled) setState(State::kDisabled);
    return;
  }
  if (status().state == State::kDisabled) setState(State::kIdle);
  if (WiFi.status() != WL_CONNECTED) return;

  const unsigned long now = millis();

  // Is there anything to do?
  bool due = s_check_requested || s_install_requested;
  if (!due && adsb::lastUpdateMs() != 0) {
    // First check a couple of minutes after the radar is up and running.
    if (s_next_check_ms == 0) s_next_check_ms = now + kFirstCheckAfterMs;
    due = static_cast<long>(now - s_next_check_ms) >= 0;
  }
  if (!due) return;

  // Memory moves around as other downloads finish: if it's short right now,
  // wait for a better moment (keeping the request) rather than failing.
  const uint32_t need = s_install_requested ? kInstallBlockBytes : kMinBlockBytes;
  if (ESP.getMaxAllocHeap() < need) {
    if (s_memory_wait_since == 0) {
      s_memory_wait_since = now | 1UL;
      Serial.printf("update: waiting for memory (largest block %u KB)\n",
                    static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024U));
    }
    if (now - s_memory_wait_since < kMemoryWaitMs) return;
  }
  s_memory_wait_since = 0;

  if (s_install_requested) {
    s_install_requested = false;
    if (status().state == State::kAvailable) install();
    return;
  }

  s_check_requested = false;
  s_cut_retries = 0;
  check();
  if (mode == kModeAuto && status().state == State::kAvailable) install();
}

bool updateWaiting() {
  // Only when installs are left to the person (the default); auto-update just
  // installs, and with updates off nothing is checked.
  if (ui::radar::settings().updates != 1) return false;
  return s_pending[0] != '\0' || status().state == State::kAvailable;
}

void requestCheck() { s_check_requested = true; }

void requestInstall() {
  s_cut_retries = 0;
  s_install_requested = true;
}

void markHealthy() {
  static bool done = false;
  if (done) return;
  done = true;
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(running, &st) == ESP_OK &&
      st == ESP_OTA_IMG_PENDING_VERIFY) {
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("update: new firmware works, keeping it");
  }
}

bool releaseNotes(char* out, size_t len) {
  if (len == 0) return false;
  portENTER_CRITICAL(&s_mux);
  const bool ok = s_notes[0] != '\0' &&
                  strcmp(s_notes_version, s_status.latest) == 0;
  if (ok) {
    strncpy(out, s_notes, len - 1);
    out[len - 1] = '\0';
  }
  portEXIT_CRITICAL(&s_mux);
  return ok;
}

Status status() {
  portENTER_CRITICAL(&s_mux);
  const Status copy = s_status;
  portEXIT_CRITICAL(&s_mux);
  return copy;
}

}  // namespace services::updater
