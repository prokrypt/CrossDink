#pragma once

#include <sdk/dessen_abi.h>

#include <cstddef>
#include <cstring>

#include "CrossPointSettings.h"
#include "activities/reader/DailyReadingStats.h"
#include "activities/reader/GlobalReadingStats.h"

// The reading summary an app reads as the file PATH (docs/sd-plugins.md; the
// path is upstream's, so the same app works on both firmwares). Read from the
// card once per app launch.
class DessenReadingStats {
 public:
  static constexpr const char* PATH = "/.crossink/reading-stats-v1";

  int read(uint8_t* out, const uint32_t cap) {
    if (!SETTINGS.shouldTrackReadingStats()) return DSN_ERR_DENIED;
    if (cap < sizeof(snapshot)) return DSN_ERR_TOO_BIG;
    if (!status) status = capture();
    if (status > 0) memcpy(out, &snapshot, sizeof(snapshot));
    return status;
  }

 private:
  static constexpr uint32_t DAYS = 28;
  // Little endian, as the ESP32 is.
  struct Snapshot {
    uint16_t year;
    uint8_t month, day, weekday, previousMonthDays;
    uint16_t currentStreak, bestStreak, reserved;
    uint32_t seconds[DAYS];
  } snapshot{};
  static_assert(sizeof(Snapshot) == 124 && offsetof(Snapshot, seconds) == 12);
  int status = 0;

  int capture() {
    ReadingStatsDateTime now;
    if (!getCurrentLocalDailyReadingDateTime(now)) return DSN_ERR_UNAVAILABLE;
    const ReadingStatsDate& date = now.date;
    if (!DailyReadingStats::secondsForRange(readingStatsDayIndex(date) - (DAYS - 1), snapshot.seconds, DAYS))
      return DSN_ERR_IO;
    const auto stats = GlobalReadingStats::load();
    snapshot.year = date.year;
    snapshot.month = date.month;
    snapshot.day = date.day;
    snapshot.weekday = readingStatsDayOfWeekIndex(date);
    snapshot.previousMonthDays = date.month == 1 ? 31 : daysInMonth(date.year, date.month - 1);
    snapshot.currentStreak = stats.currentReadingStreak(&date);
    snapshot.bestStreak = stats.displayLongestReadingStreak();
    return sizeof(snapshot);
  }
};
