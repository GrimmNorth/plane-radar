#pragma once

#include <cstddef>
#include <cstdint>

namespace services::updater {

/**
 * Firmware updates published on this project's GitHub Pages site
 * (config::kUpdateBaseUrl) by the Publish workflow.
 *
 * The site carries manifest.json (version, file name, size, SHA-256) and
 * manifest.sig, an ECDSA P-256 signature of it made with the project's private
 * key. The radar only installs firmware whose manifest verifies against the
 * public key built into it (keys/update_public_key.pem) and whose download
 * matches the manifest's size and hash. A new version must then prove itself
 * (a successful aircraft fetch) or the bootloader goes back to the old one.
 */

enum class State : uint8_t {
  kDisabled,     // no public key in this build, or updates turned off
  kIdle,         // not checked yet
  kChecking,
  kUpToDate,
  kAvailable,    // newer signed version found
  kDownloading,
  kRestarting,   // installed, about to restart
  kError,
};

struct Status {
  State state;
  /** Newest version found (e.g. "4.0.1"), empty if none checked. */
  char latest[16];
  /** Download progress, 0-100. */
  uint8_t progress;
  /** Last problem, in plain words (empty if none). */
  char error[64];
  /** millis() of the last finished check (0 = never). */
  unsigned long checked_ms;
  /** The last update didn't start, so the radar went back to this version. */
  bool rolled_back;
};

/** Call once at boot, after the watchdog. */
void init();

/**
 * Do scheduled checks and requested checks/installs. Call from the fetch task
 * only: downloads use a secure connection, and the fetch task is the one place
 * those happen, so they never run two at once.
 */
void loop();

/** Ask for a check soon (settings page button). Safe from any task. */
void requestCheck();

/** Ask for the found version to be installed. Safe from any task. */
void requestInstall();

/**
 * The firmware works (it fetched aircraft): keep it. Until this is called
 * after an update, a restart takes the radar back to the previous version.
 */
void markHealthy();

/**
 * "What's new" for the newest version found, if the release has notes
 * (plain text, one point per line). Returns false when there are none.
 * Safe from any task.
 */
bool releaseNotes(char* out, size_t len);

/**
 * A newer version is waiting and installs are left to the person (so the
 * start-up screen can say so). Remembered over restarts.
 */
bool updateWaiting();

/** Snapshot of the current status. Safe from any task. */
Status status();

}  // namespace services::updater
