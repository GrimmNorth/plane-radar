#pragma once

namespace services::mqtt {

/**
 * Start the background MQTT task. It connects when Home Assistant is enabled
 * on the settings page, announces sensors via MQTT discovery and publishes
 * the aircraft picture after every ADS-B fetch.
 */
void start();

/** Short human-readable status for the settings page. */
const char* status();

}  // namespace services::mqtt
