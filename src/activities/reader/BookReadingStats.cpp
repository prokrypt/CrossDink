#include "BookReadingStats.h"

#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstring>

#include "ReaderExitSave.h"
#include "TwoSlotFile.h"
#include "util/StatsStorage.h"

namespace {
// Binary layout v1 (11 bytes):
//   [0]     version (= 1)
//   [1-2]   sessionCount        uint16_t LE
//   [3-6]   totalReadingSeconds uint32_t LE
//   [7-10]  totalPagesTurned    uint32_t LE
//
// Binary layout v2 (12 bytes):
//   [0]     version (= 2)
//   [1-2]   sessionCount        uint16_t LE
//   [3-6]   totalReadingSeconds uint32_t LE
//   [7-10]  totalPagesTurned    uint32_t LE
//   [11]    isCompleted         uint8_t
//
// Binary layout v3 (16 bytes):
//   [0]      version (= 3)
//   [1-2]    sessionCount              uint16_t LE
//   [3-6]    totalReadingSeconds       uint32_t LE
//   [7-10]   totalPagesTurned          uint32_t LE
//   [11]     isCompleted               uint8_t
//   [12-13]  avgSecondsPerForwardPage  uint16_t LE
//   [14-15]  paceSampleCount           uint16_t LE
//
// Binary layout v4 (69 bytes):
//   [0]      version (= 4)
//   [1-2]    sessionCount              uint16_t LE
//   [3-6]    totalReadingSeconds       uint32_t LE
//   [7-10]   totalPagesTurned          uint32_t LE
//   [11]     isCompleted               uint8_t
//   [12-13]  avgSecondsPerForwardPage  uint16_t LE
//   [14-15]  paceSampleCount           uint16_t LE
//   [16]     flags bit0=startDateManual bit1=finishedDateManual
//   [17-18]  startDate.year            uint16_t LE
//   [19]     startDate.month           uint8_t
//   [20]     startDate.day             uint8_t
//   [21-22]  finishedDate.year         uint16_t LE
//   [23]     finishedDate.month        uint8_t
//   [24]     finishedDate.day          uint8_t
//   [25-40]  timeOfDaySeconds[4]       uint32_t LE each
//   [41-68]  dayOfWeekSeconds[7]       uint32_t LE each
//
// Binary layout v5 (73 bytes):
//   [0-68]   v4 fields
//   [69-72]  estimatedTimeLeftSeconds  uint32_t LE, 0 means unavailable
//
// Binary layout v6 (75 bytes): v5 fields plus paceFractionMillis at [73-74].
// This reader's file appends the EPUB reading speed totals (85 bytes): words [75-78],
// seconds [79-82], samples [83-84]; and the sync counter ID (101 bytes): [85-100].
// Still version 6 under the same name: builds that predate either read the bytes they
// know. They cannot order longer slots, so a rollback may come up one save old, never older;
// two_slot::order finds their saves again after the next update.
static constexpr uint8_t STATS_FILE_VERSION = 6;
static constexpr uint8_t STATS_FILE_VERSION_V5 = 5;
static constexpr uint8_t STATS_FILE_VERSION_V2 = 2;
static constexpr uint8_t STATS_FILE_VERSION_V1 = 1;
static constexpr uint8_t STATS_FILE_VERSION_V3 = 3;
static constexpr uint8_t STATS_FILE_VERSION_V4 = 4;
static constexpr int STATS_FILE_SIZE_V1 = 11;
static constexpr int STATS_FILE_SIZE_V2 = 12;
static constexpr int STATS_FILE_SIZE_V3 = 16;
static constexpr int STATS_FILE_SIZE_V4 = 69;
static constexpr int STATS_FILE_SIZE_V5 = 73;
static constexpr int STATS_FILE_SIZE_V6 = 75;
static constexpr int STATS_FILE_SIZE_SPEED = 85;
static constexpr int STATS_FILE_SIZE = 101;
static constexpr two_slot::OlderSizes OLDER_SLOT_SIZES = {STATS_FILE_SIZE_SPEED, STATS_FILE_SIZE_V6};
static_assert(STATS_FILE_SIZE <= two_slot::MAX_PAYLOAD_BYTES, "stats slot exceeds two_slot buffers");
static constexpr uint16_t MAX_PACE_SAMPLE_COUNT = 1000;
static constexpr uint8_t FLAG_START_DATE_MANUAL = 1u << 0;
static constexpr uint8_t FLAG_FINISHED_DATE_MANUAL = 1u << 1;
static constexpr uint8_t OLDEST_VERSIONED_STATS_FILE_VERSION = 4;
static constexpr const char* LEGACY_STATS_FILE_NAME = "stats.bin";

std::string statsFileNameForVersion(const uint8_t version) {
  char buf[16];
  snprintf(buf, sizeof(buf), "stats_v%u.bin", version);
  return std::string(buf);
}

uint16_t readLe16(const uint8_t* data, const int offset) {
  return static_cast<uint16_t>(data[offset]) | (static_cast<uint16_t>(data[offset + 1]) << 8);
}

bool validPaceFraction(const uint8_t* data) {
  const uint16_t fraction = readLe16(data, 73);
  return fraction < 1000 && (readLe16(data, 12) != UINT16_MAX || fraction == 0);
}

// The part of a payload this build reads; bytes appended by a newer build are ignored.
size_t usedSize(const size_t size) {
  for (const size_t known : {STATS_FILE_SIZE, STATS_FILE_SIZE_SPEED, STATS_FILE_SIZE_V6}) {
    if (size >= known) return known;
  }
  return size;
}

// Every layout load() understands; anything else falls through to the other slot.
bool isKnownLayout(const uint8_t* data, const size_t size) {
  const size_t n = usedSize(size);
  return (n == STATS_FILE_SIZE_V1 && data[0] == STATS_FILE_VERSION_V1) ||
         (n == STATS_FILE_SIZE_V2 && data[0] == STATS_FILE_VERSION_V2) ||
         (n == STATS_FILE_SIZE_V3 && data[0] == STATS_FILE_VERSION_V3) ||
         (n == STATS_FILE_SIZE_V4 && data[0] == STATS_FILE_VERSION_V4) ||
         (n == STATS_FILE_SIZE_V5 && data[0] == STATS_FILE_VERSION_V5) ||
         (n >= STATS_FILE_SIZE_V6 && data[0] == STATS_FILE_VERSION && validPaceFraction(data));
}

// This reader's copy, stats_v6_<readerId>.bin (util/StatsStorage.h); "" without a device identity.
std::string localStatsPath(const std::string& cachePath) {
  return StatsStorage::localPath(cachePath + "/" + statsFileNameForVersion(STATS_FILE_VERSION));
}

// The newest existing file older builds wrote (unqualified names), or "" when there is none.
std::string firstLegacyFile(const std::string& cachePath) {
  for (uint8_t version = STATS_FILE_VERSION; version >= OLDEST_VERSIONED_STATS_FILE_VERSION; --version) {
    const std::string path = cachePath + "/" + statsFileNameForVersion(version);
    for (const char* suffix : {"", ".bak"}) {
      if (Storage.exists((path + suffix).c_str())) return path + suffix;
    }
  }
  const std::string legacyPath = cachePath + "/" + LEGACY_STATS_FILE_NAME;
  return Storage.exists(legacyPath.c_str()) ? legacyPath : std::string();
}

// Formats older builds wrote, read only when this reader owns them: unqualified
// stats_v6 and v5 (two-slot), v4 (a bare payload) and stats.bin; read until the
// first save, which writes this reader's copy and leaves them for older firmware.
size_t readMigrationSource(const std::string& cachePath, uint8_t* data) {
  const std::string first = firstLegacyFile(cachePath);
  if (first.empty() || StatsStorage::legacyOwner(first) != StatsStorage::Owner::Me) return 0;
  for (uint8_t version = STATS_FILE_VERSION; version >= OLDEST_VERSIONED_STATS_FILE_VERSION; --version) {
    const std::string previousName = statsFileNameForVersion(version);
    const std::string previousPath = cachePath + "/" + previousName;
    const std::string backupPath = previousPath + ".bak";
    if (!Storage.exists(previousPath.c_str()) && !Storage.exists(backupPath.c_str())) continue;
    // Only a file of the version's own size plus the trailer is a slot record.
    const size_t slotSize = version == STATS_FILE_VERSION ? STATS_FILE_SIZE_V6 : STATS_FILE_SIZE_V5;
    const size_t n =
        usedSize(two_slot::read("STATS", previousPath.c_str(), backupPath.c_str(), slotSize, isKnownLayout, data));
    if (n == 0) continue;
    LOG_DBG("STATS", "Migrating %s", previousName.c_str());
    return n;
  }

  const std::string legacyPath = cachePath + "/" + LEGACY_STATS_FILE_NAME;
  FsFile f;
  if (!Storage.exists(legacyPath.c_str()) || !Storage.openFileForRead("STATS", legacyPath, f)) return 0;
  LOG_DBG("STATS", "Migrating legacy %s", LEGACY_STATS_FILE_NAME);
  const int n = f.read(data, STATS_FILE_SIZE_V6);
  f.close();
  return n > 0 ? static_cast<size_t>(n) : 0;
}

uint32_t readLe32(const uint8_t* data, const int offset) {
  return static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) |
         (static_cast<uint32_t>(data[offset + 2]) << 16) | (static_cast<uint32_t>(data[offset + 3]) << 24);
}

void readCommonStats(const uint8_t* data, BookReadingStats& stats) {
  stats.sessionCount = readLe16(data, 1);
  stats.totalReadingSeconds = readLe32(data, 3);
  stats.totalPagesTurned = readLe32(data, 7);
}

void writeLe16(uint8_t* data, const int offset, const uint16_t value) {
  data[offset] = value & 0xFF;
  data[offset + 1] = (value >> 8) & 0xFF;
}

void writeLe32(uint8_t* data, const int offset, const uint32_t value) {
  data[offset] = value & 0xFF;
  data[offset + 1] = (value >> 8) & 0xFF;
  data[offset + 2] = (value >> 16) & 0xFF;
  data[offset + 3] = (value >> 24) & 0xFF;
}

ReadingStatsDate readDate(const uint8_t* data, const int offset) {
  ReadingStatsDate date;
  date.year = readLe16(data, offset);
  date.month = data[offset + 2];
  date.day = data[offset + 3];
  if (!date.isValid()) {
    date.clear();
  }
  return date;
}

}  // namespace

BookReadingStats BookReadingStats::load(const std::string& cachePath) {
  BookReadingStats stats;
  if (!loadForUpload(cachePath, stats)) stats.counterId = StatsCounterId::create();
  return stats;
}

bool BookReadingStats::loadForUpload(const std::string& cachePath, BookReadingStats& stats) {
  stats = {};
  if (const BookReadingStats* held = ReaderExitSave::book(cachePath)) {  // newer than the file
    stats = *held;
    return true;
  }
  uint8_t data[two_slot::MAX_PAYLOAD_BYTES] = {};
  const std::string statsPath = localStatsPath(cachePath);
  if (statsPath.empty()) return false;
  int n = static_cast<int>(usedSize(two_slot::read("STATS", statsPath.c_str(), (statsPath + ".bak").c_str(),
                                                   STATS_FILE_SIZE, isKnownLayout, data, OLDER_SLOT_SIZES)));
  if (n == 0) {
    n = static_cast<int>(readMigrationSource(cachePath, data));
    if (n == 0) return false;
  }

  if (n == STATS_FILE_SIZE_V1 && data[0] == STATS_FILE_VERSION_V1) {
    readCommonStats(data, stats);
    return true;
  }

  if (n == STATS_FILE_SIZE_V2 && data[0] == STATS_FILE_VERSION_V2) {
    readCommonStats(data, stats);
    stats.isCompleted = data[11] != 0;
    return true;
  }

  if (n == STATS_FILE_SIZE_V3 && data[0] == STATS_FILE_VERSION_V3) {
    readCommonStats(data, stats);
    stats.isCompleted = data[11] != 0;
    stats.avgSecondsPerForwardPage = readLe16(data, 12);
    stats.paceSampleCount = readLe16(data, 14);
    return true;
  }

  if ((n < STATS_FILE_SIZE_V6 && n != STATS_FILE_SIZE_V5 && n != STATS_FILE_SIZE_V4) ||
      (n == STATS_FILE_SIZE_V4 && data[0] != STATS_FILE_VERSION_V4) ||
      (n == STATS_FILE_SIZE_V5 && data[0] != STATS_FILE_VERSION_V5) ||
      (n >= STATS_FILE_SIZE_V6 && data[0] != STATS_FILE_VERSION)) {
    LOG_DBG("STATS", "Stats missing or version mismatch, starting fresh");
    return false;
  }
  readCommonStats(data, stats);
  stats.isCompleted = data[11] != 0;
  stats.avgSecondsPerForwardPage = readLe16(data, 12);
  stats.paceSampleCount = readLe16(data, 14);
  const uint8_t flags = data[16];
  stats.startDateManual = (flags & FLAG_START_DATE_MANUAL) != 0;
  stats.finishedDateManual = (flags & FLAG_FINISHED_DATE_MANUAL) != 0;
  stats.startDate = readDate(data, 17);
  stats.finishedDate = readDate(data, 21);
  for (size_t i = 0; i < stats.timeOfDaySeconds.size(); ++i) {
    stats.timeOfDaySeconds[i] = readLe32(data, 25 + static_cast<int>(i) * 4);
  }
  for (size_t i = 0; i < stats.dayOfWeekSeconds.size(); ++i) {
    stats.dayOfWeekSeconds[i] = readLe32(data, 41 + static_cast<int>(i) * 4);
  }
  if (n >= STATS_FILE_SIZE_V5) {
    stats.estimatedTimeLeftSeconds = readLe32(data, 69);
  }
  if (n >= STATS_FILE_SIZE_V6) {
    if (!validPaceFraction(data)) {
      LOG_ERR("STATS", "Invalid fractional reading pace");
      stats = {};
      return false;
    }
    stats.paceFractionMillis = readLe16(data, 73);
  }
  if (n >= STATS_FILE_SIZE_SPEED) {
    const BookReadingSpeed speed{readLe32(data, 75), readLe32(data, 79), readLe16(data, 83)};
    if (speed.isValid()) stats.readingSpeed = speed;
  }
  if (n == STATS_FILE_SIZE)
    memcpy(stats.counterId.bytes.data(), data + STATS_FILE_SIZE_SPEED, stats.counterId.bytes.size());
  return true;
}

uint32_t BookReadingStats::averageForwardPageMillis() const {
  return static_cast<uint32_t>(avgSecondsPerForwardPage) * 1000U + paceFractionMillis;
}

void BookReadingStats::setAverageForwardPageMillis(const uint32_t millis) {
  const uint32_t bounded = std::min<uint32_t>(millis, static_cast<uint32_t>(UINT16_MAX) * 1000U);
  avgSecondsPerForwardPage = bounded / 1000U;
  paceFractionMillis = bounded % 1000U;
}

void BookReadingStats::recordForwardPageRead(uint32_t seconds) {
  if (seconds == 0) {
    return;
  }
  if (seconds > UINT16_MAX) {
    seconds = UINT16_MAX;
  }

  const uint32_t sampleMillis = seconds * 1000U;
  if (paceSampleCount == 0 || averageForwardPageMillis() == 0) {
    setAverageForwardPageMillis(sampleMillis);
    paceSampleCount = 1;
    return;
  }

  const uint16_t weight = std::min(paceSampleCount, MAX_PACE_SAMPLE_COUNT);
  // Keep the fractional part across updates and reopen; round only at millisecond precision.
  const uint64_t total = static_cast<uint64_t>(averageForwardPageMillis()) * weight + sampleMillis;
  setAverageForwardPageMillis(static_cast<uint32_t>((total + (weight + 1U) / 2U) / (weight + 1U)));
  if (paceSampleCount < MAX_PACE_SAMPLE_COUNT) ++paceSampleCount;
}

void BookReadingStats::formatDuration(uint32_t seconds, char* buf, size_t len) {
  if (seconds < 60) {
    snprintf(buf, len, "%s", tr(STR_STATS_LESS_THAN_MIN));
    return;
  }
  const uint32_t hours = seconds / 3600;
  const uint32_t minutes = (seconds % 3600) / 60;
  if (hours == 0) {
    snprintf(buf, len, "%lu%s", static_cast<unsigned long>(minutes), tr(STR_STATS_MINUTE_SUFFIX));
  } else {
    snprintf(buf, len, "%luh %lu%s", static_cast<unsigned long>(hours), static_cast<unsigned long>(minutes),
             tr(STR_STATS_MINUTE_SUFFIX));
  }
}

const char* BookReadingStats::formatReadingSpeed(char* buf, const size_t len) const {
  if (const uint32_t wpm = readingSpeed.wordsPerMinute()) {
    snprintf(buf, len, "%lu", static_cast<unsigned long>(wpm));
    return tr(STR_STATS_EST_WPM);
  }
  snprintf(buf, len, "%.1f", readingPagesPerMinute(totalPagesTurned, totalReadingSeconds));
  return tr(STR_STATS_PAGES_PER_MIN);
}

void BookReadingStats::setCompleted(const bool completed) {
  if (isCompleted == completed) return;
  isCompleted = completed;
  if (!completed || finishedDateManual) return;

  // A previous completion is not a fallback for this one. If offline without
  // a clock, leave the date unset so sync can supply it later.
  finishedDate.clear();
  ensureFinishedDate();
}

bool BookReadingStats::ensureFinishedDate() {
  if (!isCompleted || finishedDate.isValid()) return false;

  ReadingStatsDateTime now;
  if (!getCurrentLocalDailyReadingDateTime(now)) return false;  // rejects an unset clock

  finishedDate = now.date;
  finishedDateManual = false;
  return true;
}

bool BookReadingStats::save(const std::string& cachePath) const {
  const std::string statsPath = localStatsPath(cachePath);
  if (statsPath.empty()) return false;
  const std::string backupPath = statsPath + ".bak";
  if (!Storage.exists(statsPath.c_str()) && !Storage.exists(backupPath.c_str()) &&
      !StatsStorage::beforeFirstSave(firstLegacyFile(cachePath)))
    return false;

  uint8_t data[STATS_FILE_SIZE];
  memset(data, 0, sizeof(data));
  data[0] = STATS_FILE_VERSION;
  writeLe16(data, 1, sessionCount);
  writeLe32(data, 3, totalReadingSeconds);
  writeLe32(data, 7, totalPagesTurned);
  data[11] = isCompleted ? 1 : 0;
  writeLe16(data, 12, avgSecondsPerForwardPage);
  writeLe16(data, 14, paceSampleCount);
  data[16] = (startDateManual ? FLAG_START_DATE_MANUAL : 0u) | (finishedDateManual ? FLAG_FINISHED_DATE_MANUAL : 0u);
  writeLe16(data, 17, startDate.isValid() ? startDate.year : 0);
  data[19] = startDate.isValid() ? startDate.month : 0;
  data[20] = startDate.isValid() ? startDate.day : 0;
  writeLe16(data, 21, finishedDate.isValid() ? finishedDate.year : 0);
  data[23] = finishedDate.isValid() ? finishedDate.month : 0;
  data[24] = finishedDate.isValid() ? finishedDate.day : 0;
  for (size_t i = 0; i < timeOfDaySeconds.size(); ++i) {
    writeLe32(data, 25 + static_cast<int>(i) * 4, timeOfDaySeconds[i]);
  }
  for (size_t i = 0; i < dayOfWeekSeconds.size(); ++i) {
    writeLe32(data, 41 + static_cast<int>(i) * 4, dayOfWeekSeconds[i]);
  }
  writeLe32(data, 69, estimatedTimeLeftSeconds);
  writeLe16(data, 73, paceFractionMillis);
  writeLe32(data, 75, readingSpeed.words);
  writeLe32(data, 79, readingSpeed.seconds);
  writeLe16(data, 83, readingSpeed.samples);
  memcpy(data + STATS_FILE_SIZE_SPEED, counterId.bytes.data(), counterId.bytes.size());

  // Reader exit saves unconditionally; a quick open-and-close writes nothing.
  return two_slot::write("STATS", statsPath.c_str(), backupPath.c_str(), data, sizeof(data), OLDER_SLOT_SIZES);
}

bool BookReadingStats::remove(const std::string& cachePath) {
  const std::string statsPath = localStatsPath(cachePath);
  if (statsPath.empty()) return false;
  // Older builds' files go only when this reader owns them; another reader's stay its own.
  const std::string legacy = firstLegacyFile(cachePath);
  const StatsStorage::Owner owner = legacy.empty() ? StatsStorage::Owner::Other : StatsStorage::legacyOwner(legacy);
  if (owner == StatsStorage::Owner::Unknown) return false;
  const std::string legacyStatsPath = cachePath + "/" + LEGACY_STATS_FILE_NAME;
  bool ok = true;
  const auto removeIfPresent = [&ok](const std::string& path) {
    if (Storage.exists(path.c_str()) && !Storage.remove(path.c_str())) {
      LOG_ERR("STATS", "Could not delete %s", path.c_str());
      ok = false;
    }
  };

  // Remove fallback sources from oldest to newest. Keeping the canonical file
  // until every fallback is gone prevents an interrupted reset from reviving
  // older stats on the next load.
  if (owner == StatsStorage::Owner::Me) {
    removeIfPresent(legacyStatsPath);
    // Older versions, including a previous firmware's second slot or recovery files.
    for (uint8_t version = OLDEST_VERSIONED_STATS_FILE_VERSION; version <= STATS_FILE_VERSION; ++version) {
      const std::string versionPath = cachePath + "/" + statsFileNameForVersion(version);
      for (const char* suffix : {".tmp", ".bak", ""}) removeIfPresent(versionPath + suffix);
    }
  }
  removeIfPresent(statsPath + ".bak");
  // Keep the canonical file when a recovery artifact could not be removed.
  // Otherwise a later load could restore stats that the user just reset.
  if (ok) removeIfPresent(statsPath);
  return ok;
}

bool BookReadingStats::fallbackTimeLeft(const float progressPercent, uint32_t& seconds) const {
  seconds = 0;
  if (progressPercent <= 0.0f || progressPercent >= 100.0f || totalReadingSeconds < 120) {
    return false;
  }

  const float progress = progressPercent / 100.0f;
  const float estimate = (static_cast<float>(totalReadingSeconds) * (1.0f - progress)) / progress;
  if (estimate <= 0.0f) {
    return false;
  }
  seconds = static_cast<uint32_t>(estimate + 0.5f);
  return seconds > 0;
}

bool BookReadingStats::finishDateFromDailyPace(const ReadingStatsDateTime& today,
                                               const uint32_t estimatedReadingSeconds,
                                               ReadingStatsDate& outDate) const {
  outDate = {};
  if (!today.isValid() || !startDate.isValid() || estimatedReadingSeconds == 0 || totalReadingSeconds == 0) {
    return false;
  }

  const uint16_t elapsedDays = readingSpanDaysElapsed(startDate, today.date);
  const uint16_t readingDays = std::max<uint16_t>(1, elapsedDays);

  // Convert remaining reading time into calendar time using the book's average reading seconds per calendar day.
  const uint64_t estimatedCalendarSeconds =
      (static_cast<uint64_t>(estimatedReadingSeconds) * static_cast<uint64_t>(readingDays) * 86400ULL +
       static_cast<uint64_t>(totalReadingSeconds) / 2ULL) /
      static_cast<uint64_t>(totalReadingSeconds);
  if (estimatedCalendarSeconds == 0) {
    return false;
  }

  ReadingStatsDateTime estimatedFinish = today;
  addSecondsToReadingStatsDateTime(estimatedFinish,
                                   static_cast<uint32_t>(std::min<uint64_t>(estimatedCalendarSeconds, UINT32_MAX)));
  outDate = estimatedFinish.date;
  return outDate.isValid();
}
