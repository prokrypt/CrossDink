#include <ReadingStatsUtils.h>

#include <cstring>
#include <vector>

#include "ReaderExitSave.h"
#include "StatsBackup.h"

void recordReadingSpanIntoBuckets(std::array<uint32_t, READING_TIME_BUCKET_COUNT>&,
                                  std::array<uint32_t, READING_DAY_OF_WEEK_COUNT>&, const ReadingStatsDateTime&,
                                  uint32_t) {}
void recordReadingSpanIntoHistory(uint32_t&, std::array<uint8_t, READING_HISTORY_BYTES>&, const ReadingStatsDateTime&,
                                  uint32_t) {}
void mergeReadingHistory(uint32_t&, std::array<uint8_t, READING_HISTORY_BYTES>&, uint32_t,
                         const std::array<uint8_t, READING_HISTORY_BYTES>&) {}
uint16_t computeReadingHistoryLongestStreak(uint32_t, const std::array<uint8_t, READING_HISTORY_BYTES>&) { return 0; }
uint16_t computeReadingHistoryCurrentStreak(uint32_t, const std::array<uint8_t, READING_HISTORY_BYTES>&,
                                            const ReadingStatsDate*) {
  return 0;
}

namespace ReaderExitSave {
const GlobalReadingStats* global() { return nullptr; }
}  // namespace ReaderExitSave

std::vector<uint8_t> g_statsBackup;
size_t readNewestStatsBackup(bool (*accept)(const uint8_t*, size_t), uint8_t* out, size_t) {
  if (g_statsBackup.empty() || !accept(g_statsBackup.data(), g_statsBackup.size())) return 0;
  memcpy(out, g_statsBackup.data(), g_statsBackup.size());
  return g_statsBackup.size();
}
