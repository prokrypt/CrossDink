#include "StatsBackup.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "GlobalReadingStats.h"
#include "ReadingStatsUtils.h"
#include "StatsBackupNames.h"

namespace {
constexpr char LOG_TAG[] = "SBACK";
constexpr char BACKUP_DIR[] = "/.crossdink-stats-backup";
constexpr int DEFAULT_BACKUP_KEEP_COUNT = 7;

struct BackupName {
  char value[64] = {};
};

bool isStatsBackupFileName(const char* name) {
  if (!name || strncmp(name, "stats_", 6) != 0) return false;
  const size_t len = strlen(name);
  return len > 10 && strcmp(name + len - 4, ".bin") == 0;
}

bool copyString(const char* src, char* dst, const size_t dstLen) {
  if (!dst || dstLen == 0) return false;
  const int written = snprintf(dst, dstLen, "%s", src ? src : "");
  return written > 0 && static_cast<size_t>(written) < dstLen;
}

bool buildDatedBackupName(const ReadingStatsDateTime& dt, const bool manual, char* out, const size_t outLen) {
  int written = 0;
  if (manual) {
    written = snprintf(out, outLen, "stats_%04u-%02u-%02u_%02u%02u.bin", static_cast<unsigned>(dt.date.year),
                       static_cast<unsigned>(dt.date.month), static_cast<unsigned>(dt.date.day),
                       static_cast<unsigned>(dt.hour), static_cast<unsigned>(dt.minute));
  } else {
    written = snprintf(out, outLen, "stats_%04u-%02u-%02u.bin", static_cast<unsigned>(dt.date.year),
                       static_cast<unsigned>(dt.date.month), static_cast<unsigned>(dt.date.day));
  }
  return written > 0 && static_cast<size_t>(written) < outLen;
}

bool parseIncrementingIndex(const char* name, uint32_t& outIndex) {
  constexpr char prefix[] = "stats_backup_";
  constexpr size_t prefixLen = sizeof(prefix) - 1;
  if (!name || strncmp(name, prefix, prefixLen) != 0) return false;
  const char* digits = name + prefixLen;
  const char* suffix = strstr(digits, ".bin");
  if (!suffix || suffix == digits || suffix[4] != '\0') return false;

  uint32_t value = 0;
  for (const char* p = digits; p < suffix; ++p) {
    if (!std::isdigit(static_cast<unsigned char>(*p))) return false;
    value = value * 10u + static_cast<uint32_t>(*p - '0');
  }
  if (value == 0) return false;
  outIndex = value;
  return true;
}

bool nextIncrementingBackupName(char* out, const size_t outLen) {
  FsFile dir = Storage.open(BACKUP_DIR);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    const int written = snprintf(out, outLen, "stats_backup_%03u.bin", 1u);
    return written > 0 && static_cast<size_t>(written) < outLen;
  }

  char name[128];
  uint32_t maxIndex = 0;
  for (FsFile file = dir.openNextFile(); file; file = dir.openNextFile()) {
    const bool isDirectory = file.isDirectory();
    const size_t nameLen = file.getName(name, sizeof(name));
    file.close();
    if (isDirectory || nameLen == 0) continue;

    uint32_t index = 0;
    if (parseIncrementingIndex(name, index) && index > maxIndex) {
      maxIndex = index;
    }
  }
  dir.close();

  const int written = snprintf(out, outLen, "stats_backup_%03u.bin", static_cast<unsigned>(maxIndex + 1));
  return written > 0 && static_cast<size_t>(written) < outLen;
}

bool chooseBackupName(const bool manual, char* out, const size_t outLen) {
  ReadingStatsDateTime now;
  if (getCurrentLocalReadingStatsDateTime(now)) {
    return buildDatedBackupName(now, manual, out, outLen);
  }
  return nextIncrementingBackupName(out, outLen);
}

bool readStatsFile(std::array<uint8_t, GlobalReadingStats::CURRENT_FILE_SIZE>& buffer, size_t& outSize) {
  outSize = GlobalReadingStats::readLocalFile(buffer);
  if (outSize < GlobalReadingStats::MIN_SUPPORTED_FILE_SIZE) {
    LOG_ERR(LOG_TAG, "No readable global stats to back up");
    return false;
  }
  return true;
}

bool writeBackupFile(const char* path, const uint8_t* data, const size_t size) {
  const std::string tmpPath = std::string(path) + ".tmp";
  if (Storage.exists(tmpPath.c_str()) && !Storage.remove(tmpPath.c_str())) {
    LOG_ERR(LOG_TAG, "Could not remove stale backup temp file: %s", tmpPath.c_str());
    return false;
  }

  FsFile file;
  if (!Storage.openFileForWrite(LOG_TAG, tmpPath.c_str(), file)) {
    LOG_ERR(LOG_TAG, "Could not open backup temp file: %s", tmpPath.c_str());
    return false;
  }

  const size_t written = file.write(data, size);
  if (written != size) {
    LOG_ERR(LOG_TAG, "Short write for backup temp file %s: %u/%u bytes", tmpPath.c_str(),
            static_cast<unsigned>(written), static_cast<unsigned>(size));
    file.close();
    Storage.remove(tmpPath.c_str());
    return false;
  }

  file.flush();
  if (!file.sync()) {
    LOG_ERR(LOG_TAG, "Failed to sync backup temp file: %s", tmpPath.c_str());
    file.close();
    Storage.remove(tmpPath.c_str());
    return false;
  }

  if (!file.close()) {
    LOG_ERR(LOG_TAG, "Failed to close backup temp file: %s", tmpPath.c_str());
    Storage.remove(tmpPath.c_str());
    return false;
  }

  if (Storage.exists(path) && !Storage.remove(path)) {
    LOG_ERR(LOG_TAG, "Could not replace backup file: %s", path);
    Storage.remove(tmpPath.c_str());
    return false;
  }

  if (!Storage.rename(tmpPath.c_str(), path)) {
    LOG_ERR(LOG_TAG, "Could not publish backup file: %s", path);
    Storage.remove(tmpPath.c_str());
    return false;
  }

  return true;
}

}  // namespace

bool backupGlobalStats(const bool manual, char* outFileName, const size_t outFileNameLen) {
  if (!Storage.ensureDirectoryExists(BACKUP_DIR)) {
    LOG_ERR(LOG_TAG, "Could not create stats backup directory: %s", BACKUP_DIR);
    return false;
  }

  char fileName[64];
  if (!chooseBackupName(manual, fileName, sizeof(fileName))) {
    LOG_ERR(LOG_TAG, "Could not choose stats backup filename");
    return false;
  }

  char backupPath[128];
  const int pathWritten = snprintf(backupPath, sizeof(backupPath), "%s/%s", BACKUP_DIR, fileName);
  if (pathWritten <= 0 || static_cast<size_t>(pathWritten) >= sizeof(backupPath)) {
    LOG_ERR(LOG_TAG, "Could not build backup path");
    return false;
  }

  // Automatic backups are dated: one per day, the first sleep's. The live
  // stats stay current; the backup lags by up to a day.
  if (!manual && Storage.exists(backupPath)) {
    if (outFileName != nullptr && outFileNameLen > 0) {
      copyString(fileName, outFileName, outFileNameLen);
    }
    LOG_DBG(LOG_TAG, "Automatic stats backup already made today: %s", backupPath);
    return true;
  }

  std::array<uint8_t, GlobalReadingStats::CURRENT_FILE_SIZE> data{};
  size_t dataSize = 0;
  if (!readStatsFile(data, dataSize)) return false;

  if (!writeBackupFile(backupPath, data.data(), dataSize)) return false;
  pruneBackups(DEFAULT_BACKUP_KEEP_COUNT);

  if (outFileName != nullptr && outFileNameLen > 0) {
    copyString(fileName, outFileName, outFileNameLen);
  }
  LOG_DBG(LOG_TAG, "Wrote stats backup: %s", backupPath);
  return true;
}

size_t readNewestStatsBackup(bool (*accept)(const uint8_t* data, size_t size), uint8_t* out, const size_t capacity) {
  FsFile dir = Storage.open(BACKUP_DIR);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return 0;
  }
  BackupName newest;
  size_t newestSize = 0;
  char name[128];
  uint8_t data[GlobalReadingStats::CURRENT_FILE_SIZE];
  for (FsFile file = dir.openNextFile(); file; file = dir.openNextFile()) {
    const size_t size = file.isDirectory() ? 0 : file.fileSize();
    if (file.getName(name, sizeof(name)) > 0 && size > 0 && size <= std::min(capacity, sizeof(data)) &&
        isStatsBackupFileName(name) && (newestSize == 0 || statsBackupNewerForRestore(name, newest.value)) &&
        file.read(data, size) == static_cast<int>(size) && accept(data, size) &&
        copyString(name, newest.value, sizeof(newest.value))) {
      memcpy(out, data, size);
      newestSize = size;
    }
    file.close();
  }
  dir.close();
  if (newestSize > 0) LOG_INF(LOG_TAG, "Read stats backup: %s", newest.value);
  return newestSize;
}

int pruneBackups(int keep) {
  if (keep < 0) return 0;

  FsFile dir = Storage.open(BACKUP_DIR);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return 0;
  }

  char name[128];
  std::vector<BackupName> names;
  names.reserve(16);
  for (FsFile file = dir.openNextFile(); file; file = dir.openNextFile()) {
    const bool isDirectory = file.isDirectory();
    const size_t nameLen = file.getName(name, sizeof(name));
    file.close();
    if (isDirectory || nameLen == 0 || !isStatsBackupFileName(name)) continue;

    BackupName backupName;
    if (copyString(name, backupName.value, sizeof(backupName.value))) {
      names.push_back(backupName);
    }
  }
  dir.close();

  // Keep the newest `keep` of each set; the newest file of a set is never removed.
  keep = std::max(keep, 1);
  int removed = 0;
  for (const bool daily : {true, false}) {
    std::vector<BackupName> set;
    set.reserve(names.size());
    std::copy_if(names.begin(), names.end(), std::back_inserter(set),
                 [daily](const BackupName& n) { return isDailyStatsBackupName(n.value) == daily; });
    if (static_cast<int>(set.size()) <= keep) continue;

    std::sort(set.begin(), set.end(),
              [](const BackupName& lhs, const BackupName& rhs) { return statsBackupOlder(lhs.value, rhs.value); });

    const int toRemove = static_cast<int>(set.size()) - keep;
    for (int i = 0; i < toRemove; ++i) {
      char path[128];
      const int pathWritten = snprintf(path, sizeof(path), "%s/%s", BACKUP_DIR, set[static_cast<size_t>(i)].value);
      if (pathWritten <= 0 || static_cast<size_t>(pathWritten) >= sizeof(path)) continue;
      if (Storage.remove(path)) {
        removed++;
      } else {
        LOG_ERR(LOG_TAG, "Failed to prune stats backup: %s", path);
      }
    }
  }

  if (removed > 0) {
    LOG_DBG(LOG_TAG, "Pruned %d old stats backup(s)", removed);
  }
  return removed;
}
