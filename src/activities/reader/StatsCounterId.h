#pragma once

#include <array>
#include <cstdint>

// Names one run of counters on the sync server, which adds the runs of a reader
// together. All zero is the run every older build counted in. Counters that
// start over (a fresh card, a reset) take a new ID with their first save, so
// their reading adds to the synced history instead of hiding behind its totals;
// copies and restored backups keep the ID they were saved with.
struct StatsCounterId {
  std::array<uint8_t, 16> bytes{};

  static StatsCounterId create();
  bool isLegacy() const { return bytes == decltype(bytes){}; }
  void hex(char (&out)[33]) const;
};
