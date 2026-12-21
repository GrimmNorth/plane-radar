#pragma once

#include <cstddef>

namespace services::remote {

/**
 * Banner messages from the radar itself (e.g. update progress), handed to the
 * main loop. Safe to call from any task.
 */

/** Show a banner on the screen for `seconds`. */
void showSystemMessage(const char* text, unsigned seconds = 20);

/** Current message, if one is showing. Returns false otherwise. */
bool currentMessage(char* out, size_t len);

}  // namespace services::remote
