#pragma once

#include <cstddef>

namespace services::remote {

/**
 * Messages from the web endpoint (/radar/message), handed to the main loop. Safe to call from any task.
 */

/** Show a message banner on the screen for `seconds` (if messages are on). */
void showMessage(const char* text, unsigned seconds = 20);

/** Show a banner from the radar itself (e.g. update progress), even when web
 *  messages are turned off. */
void showSystemMessage(const char* text, unsigned seconds = 20);

/** Current message, if one is showing. Returns false otherwise. */
bool currentMessage(char* out, size_t len);

}  // namespace services::remote
