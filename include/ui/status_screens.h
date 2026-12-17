#pragma once

/** Short start-up screen: name, firmware version and model. */
void statusScreenSplash();
void statusScreenPortal();
void statusScreenConnectFailed();
void statusScreenWifiReset();

/** A QR code that opens the settings page, with the IP address under it as a
 *  backup (shown at boot). wait_for_tap says "Tap to continue" instead of
 *  "Settings page", for the first start after WiFi setup. */
void statusScreenConnected(const char* ip, bool wait_for_tap);
/** "Set your location" with the settings address (while no location is set). */
void statusScreenSetLocation(const char* ip);

/** Saved-network connect animation (call Tick until connect finishes). */
void statusScreenConnectingBegin(const char* ssid);
void statusScreenConnectingTick();

/** Still screen while a firmware update downloads (percentage 0-100). */
void statusScreenUpdating(int percent);
