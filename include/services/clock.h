#pragma once

#include <ctime>

namespace services::clock {

/** Start NTP with the saved time zone. Call after WiFi connects (safe to repeat). */
void begin();

/** Re-apply the time zone after settings change. */
void applyTimezone();

/** Local time; false until NTP has synced. */
bool localTime(struct tm* out);

/** True while night mode is on and the current hour is inside its window. */
bool inNightWindow();

}  // namespace services::clock
