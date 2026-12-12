#pragma once

/** True when the next boot should show the setup screen first (after credential reset). */
bool wifiShowsSetupScreenOnBoot();
void wifiResetCredentialsAndReboot();
/** Boot flow: connect with UI, open portal only if saved creds fail. */
bool wifiSetupConnect();
/** Reconnect using saved creds; never opens the captive portal. */
bool wifiReconnect();
/** Keeps the LAN config portal alive; call every loop() iteration. */
void wifiLoop();
bool wifiBootButtonPressed();
/** GPIO + interrupt setup; call once early in setup(). */
void bootButtonInit();
/** Latched short tap (survives blocking HTTP/display work). */
bool bootButtonConsumeTap();
/** Latched double-tap: two quick taps (the first is not reported as a tap). */
bool bootButtonConsumeDoubleTap();
/** While true, a lone tap is only reported once the double-tap window has
 *  passed with no second tap (so a double-tap doesn't also count as a tap). */
void bootButtonDeferTaps(bool defer);
/** Latched hold: pressed for ~1-3 s, then let go (change range). */
bool bootButtonConsumeHold();
/** How long the button has been held so far (0 when it's up). */
unsigned long bootButtonHeldMs();
/** Call each loop iteration; triggers WiFi reset on long hold. */
void bootButtonPollLongPress();
