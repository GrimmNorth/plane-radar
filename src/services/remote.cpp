#include "services/remote.h"

#include <Arduino.h>

#include <cstring>

#include "ui/radar_options.h"

namespace services::remote {

namespace {

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
char s_message[64] = "";
unsigned long s_message_until_ms = 0;

}  // namespace

void showMessage(const char* text, unsigned seconds) {
  if (!ui::radar::settings().messages || text == nullptr) return;
  showSystemMessage(text, seconds);
}

void showSystemMessage(const char* text, unsigned seconds) {
  if (text == nullptr) return;
  if (seconds < 3) seconds = 3;
  if (seconds > 300) seconds = 300;
  portENTER_CRITICAL(&s_mux);
  strncpy(s_message, text, sizeof(s_message) - 1);
  s_message[sizeof(s_message) - 1] = '\0';
  s_message_until_ms = millis() + seconds * 1000UL;
  if (s_message_until_ms == 0) s_message_until_ms = 1;
  portEXIT_CRITICAL(&s_mux);
  Serial.printf("Message: %s\n", s_message);
}

bool currentMessage(char* out, size_t len) {
  bool showing = false;
  portENTER_CRITICAL(&s_mux);
  if (s_message_until_ms != 0 && s_message[0] != '\0' &&
      static_cast<long>(millis() - s_message_until_ms) < 0) {
    strncpy(out, s_message, len - 1);
    out[len - 1] = '\0';
    showing = true;
  } else {
    s_message_until_ms = 0;
  }
  portEXIT_CRITICAL(&s_mux);
  return showing;
}

}  // namespace services::remote
