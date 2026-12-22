#include "StatsCounterId.h"

#include <cstring>

#if __has_include(<esp_random.h>)
#include <esp_random.h>
#else
#include <random>
static uint32_t esp_random() {
  static std::random_device device;
  return device();
}
#endif

StatsCounterId StatsCounterId::create() {
  StatsCounterId id;
  for (size_t i = 0; i < id.bytes.size(); i += 4) {
    const uint32_t word = esp_random();
    memcpy(&id.bytes[i], &word, sizeof(word));
  }
  id.bytes[0] |= 1;  // never the all-zero legacy ID
  return id;
}

void StatsCounterId::hex(char (&out)[33]) const {
  static constexpr char HEX_DIGITS[] = "0123456789abcdef";
  for (size_t i = 0; i < bytes.size(); ++i) {
    out[i * 2] = HEX_DIGITS[bytes[i] >> 4];
    out[i * 2 + 1] = HEX_DIGITS[bytes[i] & 15];
  }
  out[32] = '\0';
}
