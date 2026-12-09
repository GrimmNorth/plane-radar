#pragma once

#include <WebServer.h>

namespace services::settings_page {

/**
 * Add the radar settings page to the portal web server:
 *   GET  /radar         grouped settings form + live status
 *   POST /radar         save (applies straight away, no reboot)
 *   POST /radar/reboot  restart the device
 * Reachable at http://plane-radar.local/radar on the home network, and at
 * http://192.168.4.1/radar while the setup hotspot is up.
 */
void registerRoutes(WebServer& server);

}  // namespace services::settings_page
