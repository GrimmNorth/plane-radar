#include "ui/country_flags.h"

#include <cstdlib>

// Flag pictures, embedded by platformio.ini (data/flags_s.bin or
// data/flags_l.bin, made by tools/make_flags.py).
extern "C" {
#ifdef BOARD_L
extern const uint8_t s_flags_start[] asm("_binary_data_flags_l_bin_start");
extern const uint8_t s_flags_end[] asm("_binary_data_flags_l_bin_end");
#else
extern const uint8_t s_flags_start[] asm("_binary_data_flags_s_bin_start");
extern const uint8_t s_flags_end[] asm("_binary_data_flags_s_bin_end");
#endif
}

namespace ui::flags {

const uint8_t* flagForHex(const char* hex) {
  if (hex == nullptr || hex[0] == '\0' || hex[0] == '~') return nullptr;  // ~ = not a real address
  char* end = nullptr;
  const uint32_t addr = static_cast<uint32_t>(strtoul(hex, &end, 16));
  if (end == hex) return nullptr;
  // Some blocks sit inside others (e.g. Bermuda inside the UK's): the
  // narrowest match wins.
  const Block* best = nullptr;
  for (size_t i = 0; i < data::kBlockCount; ++i) {
    const Block& b = data::kBlocks[i];
    if (b.start > addr) break;  // sorted by start
    if (addr <= b.end && (best == nullptr || b.end - b.start < best->end - best->start)) {
      best = &b;
    }
  }
  if (best == nullptr || best->flag >= data::kFlagCount) return nullptr;
  constexpr size_t kBytes = static_cast<size_t>(kFlagW) * kFlagH;
  const uint8_t* p = s_flags_start + best->flag * kBytes;
  if (p + kBytes > s_flags_end) return nullptr;
  return p;
}

const uint8_t* flagForCountry(const char* iso2) {
  if (iso2 == nullptr || iso2[0] == '\0' || iso2[1] == '\0') return nullptr;
  const char a = static_cast<char>(iso2[0] | 0x20);  // to lower case
  const char b = static_cast<char>(iso2[1] | 0x20);
  for (int i = 0; i < data::kFlagCount; ++i) {
    if (data::kIso[2 * i] == a && data::kIso[2 * i + 1] == b) {
      constexpr size_t kBytes = static_cast<size_t>(kFlagW) * kFlagH;
      const uint8_t* p = s_flags_start + i * kBytes;
      return p + kBytes <= s_flags_end ? p : nullptr;
    }
  }
  return nullptr;
}

}  // namespace ui::flags
