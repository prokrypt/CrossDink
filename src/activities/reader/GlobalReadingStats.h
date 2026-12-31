#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "ReadingStatsUtils.h"
#include "StatsCounterId.h"

// Cumulative reading statistics across all books, persisted to this reader's
// /.crossdink/global_stats_<readerId>.bin (two slots, util/StatsStorage.h); an
// older build's global_stats_dink.bin or global_stats.bin is read until the first save.
struct GlobalReadingStats {
  uint32_t totalSessions = 0;        // Total book-open events across all books
  uint32_t totalReadingSeconds = 0;  // Accumulated reading time across all books
  uint32_t totalPagesTurned = 0;     // Total forward page turns after the dwell threshold
  uint32_t completedBooks = 0;       // Books manually marked as finished
  std::array<uint32_t, READING_TIME_BUCKET_COUNT> timeOfDaySeconds{};
  std::array<uint32_t, READING_DAY_OF_WEEK_COUNT> dayOfWeekSeconds{};
  uint32_t readingHistoryAnchorDay = 0;
  std::array<uint8_t, READING_HISTORY_BYTES> readingHistoryBits{};
  uint16_t longestReadingStreak = 0;

  static constexpr uint8_t CURRENT_FILE_VERSION = 3;
  static constexpr size_t CURRENT_FILE_SIZE = 159;
  static constexpr size_t MIN_SUPPORTED_FILE_SIZE = 13;

  // Loads the newest valid stats (see above). Returns default-constructed
  // stats if the file is missing or the version byte does not match.
  static GlobalReadingStats load();

  // Checked local export, never includes nearby-device snapshots.
  static bool loadForUpload(GlobalReadingStats& stats);

  // The ID of this reader's all-time counters (global_counter_id_<readerId>.bin; the stats
  // file has no room for it that older builds would accept). False: unreadable, do not upload.
  static bool counterId(StatsCounterId& id);

  // Returns true when the optional synced stats directory exists.
  static bool hasSyncedStats();

  // Loads this device's local stats plus one synced stats file per other device
  // from /.crossdink/synced_stats/. A stale file matching this device's MAC is
  // skipped to avoid double counting.
  static GlobalReadingStats loadAggregated();

  // Adds synced device stats to an already-loaded local stats snapshot. Use this
  // when the local stats may include in-memory changes that are not saved yet.
  static GlobalReadingStats loadAggregated(const GlobalReadingStats& localStats);

  // Saves stats in place to the older of this reader's two slots
  // (TwoSlotFile.h). Older builds' files are left as they are.
  void save() const;

  // Copies this device's stats payload (newest valid slot, without the slot
  // trailer) into out. Returns its size, or 0 when there is none.
  static size_t readLocalFile(std::array<uint8_t, CURRENT_FILE_SIZE>& out);

  // Replaces this reader's stats files (its slots and the older builds' files it owns) with fresh empty stats
  // without touching the backups in /.crossdink-stats-backup.
  static bool resetLocal();
  // Advances after each successful resetLocal(), so an open reader knows its
  // in-memory copy was replaced on disk. Any new path that replaces the file
  // while a reader may be open must advance it too.
  static uint32_t localResetRevision();

  // Streaks shown to the user combine the local history with the Sync Server's
  // calendar when stats sync is on for the configured account.
  uint16_t currentReadingStreak(const ReadingStatsDate* today) const;
  uint16_t displayLongestReadingStreak() const;
  // Separate server calendar; never included in loadForUpload() or Nearby exports.
  static bool saveServerStreak(const GlobalReadingStats& streak);
};

// An open reader's stats, read from the card on first use. The counters cannot be
// reached before they are loaded, so a save can never write zeros over the file.
class LazyGlobalReadingStats {
 public:
  GlobalReadingStats& get() {
    if (!loaded.load(std::memory_order_acquire)) {
      stats = GlobalReadingStats::load();
      loaded.store(true, std::memory_order_release);
    }
    return stats;
  }

 private:
  GlobalReadingStats stats;
  std::atomic<bool> loaded{false};  // the render task checkpoints the stats before a low-memory restart
};
