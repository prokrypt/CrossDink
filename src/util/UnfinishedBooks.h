#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>

// Books whose charging preparation crashed or hung the device, so the next charge passes over them
// instead of ending at the same one again. Lives in RTC no-init memory: it survives a crash reset and
// deep sleep, and a power loss clears it. So does another firmware build: it may have fixed the fault, and
// a book that was only slow when the charger was unplugged gets another try. Trivial on purpose, a
// constructor would wipe it at boot.
struct UnfinishedBooks {
  static constexpr uint32_t MAGIC = 0x55464232;  // "UFB2"

  // First call of a preparation: a book still marked as started never finished.
  void begin(const uint32_t firmwareBuild) {
    if (magic != MAGIC || build != firmwareBuild) {
      *this = {};
      magic = MAGIC;
      build = firmwareBuild;
    } else if (current != 0) {
      std::copy_backward(std::begin(skipped), std::end(skipped) - 1, std::end(skipped));  // drops the oldest
      skipped[0] = current;
      current = 0;
    }
  }

  // False for a book to pass over.
  bool start(const uint32_t bookHash) {
    const uint32_t book = bookHash != 0 ? bookHash : 1;  // 0 = none
    if (std::find(std::begin(skipped), std::end(skipped), book) != std::end(skipped)) return false;
    current = book;
    return true;
  }

  void finish() { current = 0; }

  uint32_t magic;
  uint32_t build;
  uint32_t current;
  uint32_t skipped[8];
};
