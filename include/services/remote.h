#pragma once

#include <cstddef>

namespace services::remote {

/**
 * Commands from Home Assistant (MQTT) and the web endpoint, handed to the
 * main loop. Safe to call from any task.
 */

/** Show a message banner on the screen for `seconds` (if messages are on). */
void showMessage(const char* text, unsigned seconds = 20);

/** Current message, if one is showing. Returns false otherwise. */
bool currentMessage(char* out, size_t len);

/** Manual screen switch (Home Assistant). true = on. */
void setScreenOn(bool on);
bool screenOn();

}  // namespace services::remote
