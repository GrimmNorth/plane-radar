#pragma once

/** True when the next boot should show the setup screen first (after credential reset). */
bool wifiShowsSetupScreenOnBoot();
void wifiResetCredentialsAndReboot();
/** Boot flow: connect with UI, open portal only if saved creds fail. */
bool wifiSetupConnect();
/** True when this boot went through the setup portal (first start, or a new
 *  network), as opposed to reconnecting with saved WiFi. */
bool wifiPortalUsedThisBoot();
/** Reconnect using saved creds; never opens the captive portal. */
bool wifiReconnect();
/** Keeps the LAN config portal alive; call every loop() iteration. */
void wifiLoop();
bool wifiBootButtonPressed();
/** GPIO + interrupt setup; call once early in setup(). */
void bootButtonInit();
/** Latched short tap (survives blocking HTTP/display work). */
bool bootButtonConsumeTap();
/** Latched hold: pressed for ~1-3 s, then let go (change range). */
bool bootButtonConsumeHold();
/** Latched long hold: pressed for ~3-10 s, then let go (show the IP address). */
bool bootButtonConsumeAddrHold();
/** How long the button has been held so far (0 when it's up). */
unsigned long bootButtonHeldMs();
/** Call each loop iteration; triggers WiFi reset on long hold. */
void bootButtonPollLongPress();
