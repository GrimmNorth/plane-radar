#pragma once

void statusScreenPortal();
void statusScreenConnectFailed();
void statusScreenWifiReset();

/** "Connected" with the radar's IP address and name (shown briefly at boot). */
void statusScreenConnected(const char* ip, const char* host);

/** Saved-network connect animation (call Tick until connect finishes). */
void statusScreenConnectingBegin(const char* ssid);
void statusScreenConnectingTick();

/** Still screen while a firmware update downloads (percentage 0-100). */
void statusScreenUpdating(int percent);
