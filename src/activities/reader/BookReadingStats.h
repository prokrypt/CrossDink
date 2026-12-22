#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "BookReadingSpeed.h"
#include "ReadingStatsUtils.h"
#include "StatsCounterId.h"

// Per-book reading statistics, persisted to this reader's cachePath/stats_v6_<readerId>.bin
// (util/StatsStorage.h).
struct BookReadingStats {
  uint16_t sessionCount = 0;              // Total times this book was opened
  uint32_t totalReadingSeconds = 0;       // Accumulated reading time in seconds
  uint32_t totalPagesTurned = 0;          // Total forward page turns after the dwell threshold
  bool isCompleted = false;               // Whether the user manually marked this book as finished
  uint16_t avgSecondsPerForwardPage = 0;  // Running average pace for time-left estimates
  uint16_t paceFractionMillis = 0;        // Millisecond remainder beyond avgSecondsPerForwardPage (0..999)
  uint16_t paceSampleCount = 0;           // Number of forward-page pace samples included in the average
  uint32_t estimatedTimeLeftSeconds = 0;  // Last live reader book time-left estimate; 0 means unavailable
  BookReadingSpeed readingSpeed;          // Matched EPUB word and dwell totals, local only (not synced)
  bool startDateManual = false;           // Permanent user override for the reading start date
  bool finishedDateManual = false;        // Permanent user override for the finished date
  ReadingStatsDate startDate;             // First qualifying reading date (or manual override)
  ReadingStatsDate finishedDate;          // Manual or auto-finished date on X3
  std::array<uint32_t, READING_TIME_BUCKET_COUNT> timeOfDaySeconds{};
  std::array<uint32_t, READING_DAY_OF_WEEK_COUNT> dayOfWeekSeconds{};
  StatsCounterId counterId;  // Sent with stats uploads

  // Loads stats from the newest valid slot of this reader's file, else from the
  // older builds' files this reader owns (unqualified stats_v6/v5/v4 and stats.bin).
  // Without a compatible file, returns empty stats with a new counter ID. Never writes.
  static BookReadingStats load(const std::string& cachePath);

  // Checked export: false for missing, malformed, or unsupported snapshots.
  static bool loadForUpload(const std::string& cachePath, BookReadingStats& stats);

  // Saves stats in place to the older of this reader's two slots (TwoSlotFile.h).
  // Returns false if the write failed or was refused (StatsStorage::beforeFirstSave).
  bool save(const std::string& cachePath) const;

  // Deletes this reader's slots and the older builds' files it owns. Missing
  // files are treated as success.
  static bool remove(const std::string& cachePath);

  // Changes the completed state. Finishing a book sets the finish date to today,
  // unless the user edited that date.
  void setCompleted(bool completed);

  // Fills a completed book's missing finish date from the local clock.
  // Returns true if the date was assigned. Never overwrites an existing date.
  bool ensureFinishedDate();

  uint32_t averageForwardPageMillis() const;
  void setAverageForwardPageMillis(uint32_t millis);

  // Updates the running reading pace with one forward page dwell sample.
  void recordForwardPageRead(uint32_t seconds);

  // Formats a duration in seconds into a human-readable string.
  // Output examples: "< 1 min", "45 min", "2h 30 min"
  static void formatDuration(uint32_t seconds, char* buf, size_t len);

  // Writes the estimated WPM, or pages per minute until an EPUB has enough samples. Returns the value's label.
  const char* formatReadingSpeed(char* buf, size_t len) const;

  // Time left from total reading time and progress alone; false below 2 min read or outside 0-100 %.
  bool fallbackTimeLeft(float progressPercent, uint32_t& seconds) const;

  // Finish date from the book's reading seconds per calendar day since startDate.
  bool finishDateFromDailyPace(const ReadingStatsDateTime& today, uint32_t estimatedReadingSeconds,
                               ReadingStatsDate& outDate) const;
};
