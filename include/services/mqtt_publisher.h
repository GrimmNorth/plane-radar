#pragma once

namespace services::mqtt {

/** Set up topic names. Call once at boot; doesn't start the task. */
void start();

/**
 * Call from loop(). Starts the background MQTT task the first time Home
 * Assistant is enabled on the settings page. The task announces sensors via
 * MQTT discovery and publishes the aircraft picture after every ADS-B fetch.
 */
void loop();

/** Short human-readable status for the settings page. */
const char* status();

}  // namespace services::mqtt
