#pragma once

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

}  // namespace services::watchdog
