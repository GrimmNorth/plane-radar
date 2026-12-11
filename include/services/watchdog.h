#pragma once

#include <cstdint>

namespace services::watchdog {

/** Read why the last restart happened. Call once at boot. */
void init();

/**
 * Restart the radar if no aircraft data has arrived for a few minutes while
 * WiFi is up, if free memory stays dangerously low, or at the nightly restart
 * hour when that is turned on. Call from loop().
 */
void loop();

/** Why the radar last restarted, for the settings page. */
const char* lastRestartReason();

/**
 * True after a restart the watchdog made itself (nightly, no data, low
 * memory). Those happen unattended, so boot keeps the screen dark until
 * night mode has checked the time.
 */
bool quietBoot();

/** Record how much of the download task's stack is still unused; the
 *  lowest value is kept (and logged when it drops), to size the task. */
void noteFetchStackSpare(uint32_t bytes);
/** Lowest unused stack seen for the download task, in bytes (0 = not yet). */
uint32_t fetchStackSpare();

/** Restart into newly installed firmware (shown as "Firmware update"). */
[[noreturn]] void restartForUpdate();

}  // namespace services::watchdog
