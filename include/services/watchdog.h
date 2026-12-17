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

/** Note the current free memory (cheap; rate-limited inside). The lowest total
 *  and the smallest "largest block" since boot are kept for the settings page,
 *  and logged whenever a new low is reached. */
void sampleHeap();
/** Lowest total free memory since boot, in bytes (the true low-water mark). */
uint32_t lowestFreeHeap();
/** Smallest largest-free-block seen at a sample, in bytes (0 = none yet). */
uint32_t smallestBlock();

/** The settings page is being built and sent (main loop). While set, the
 *  download task holds off starting a secure connection so the two never peak
 *  together. */
void pageBegin();
void pageEnd();
/** Download task: wait (up to max_ms) for a page being sent to finish. */
void waitForPage(unsigned long max_ms);

/** Restart into newly installed firmware (shown as "Firmware update"). */
[[noreturn]] void restartForUpdate();

}  // namespace services::watchdog
