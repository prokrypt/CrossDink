#pragma once
#include <cstdint>

#include "ReadingStatsUtils.h"

// An outbox alongside existing stats. One record per continuous session, keyed
// by a random ID that survives upload retries; only explicit acknowledgment
// permits removal. Nothing is written while paging: a session reaches the SD at
// the reader's existing stats flush points (exit, tracking toggle, restart) or
// when a pause ends it and the next accepted interval starts a new one.
namespace ReadingSessionJournal {
constexpr int16_t UNKNOWN_PROGRESS = -1;
// First and furthest displayed position on one reader-local date.
struct DayProgress {
  uint32_t day = 0;  // Days since 2000-01-01.
  int16_t startPermille = UNKNOWN_PROGRESS;
  int16_t endPermille = UNKNOWN_PROGRESS;
};
constexpr uint8_t MAX_PROGRESS_DAYS = 2;  // A session lasts at most 24 hours.
struct Record {
  char id[33]{};
  char document[33]{};
  uint64_t startedAt = 0;
  uint64_t endedAt = 0;
  uint32_t seconds = 0;
  int16_t utcOffsetMinutes = 0;
  int16_t startProgressPermille = UNKNOWN_PROGRESS;
  int16_t endProgressPermille = UNKNOWN_PROGRESS;
  uint8_t dailyProgressCount = 0;
  DayProgress dailyProgress[MAX_PROGRESS_DAYS]{};
};
using Upload = bool (*)(void*, const Record&);
bool uploadPending(Upload upload, void* context);
bool save(const Record& record);

class Session {
  Record pending{};
  ReadingStatsDateTime intervalStart{};
  int16_t intervalProgress = UNKNOWN_PROGRESS;
  uint8_t intervalOffset = 255;

 public:
  void start(const ReadingStatsDateTime& local, uint8_t offset, int16_t progressPermille = UNKNOWN_PROGRESS) {
    intervalProgress = progressPermille;
    intervalStart = local;
    intervalOffset = offset;
  }
  // Uses the same accepted page intervals as the existing daily counters.
  bool accept(const char* bookPath, const ReadingStatsDateTime& end, uint8_t offset, uint32_t seconds);
  // Saves the live session (if it reached ten seconds) and starts a new identity.
  bool flush();
};
}  // namespace ReadingSessionJournal
