#include "SleepLog.h"

#if CROSSDINK_HAS_PSRAM_LOG_RING

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PsramLog.h>
#include <esp_attr.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "BuildInfo.h"
#include "CrossPointSettings.h"

namespace {
constexpr const char* DEBUG_LOG = "/crossdink-debug.log";
constexpr const char* OLD_DEBUG_LOG = "/crossdink-debug.old.log";
constexpr size_t DEBUG_LOG_MAX_BYTES = 1024 * 1024;

#if CROSSDINK_PSRAM_LOG
constexpr uint32_t ARMED_MAGIC = 0x534C5241;  // "SLRA": the next sleep restarts

// RTC memory; power loss leaves garbage that fails the magic check.
RTC_NOINIT_ATTR uint32_t sleepRebootState;

bool logPath(char* out, const size_t size, const char* const prefix) {
  const char* sha = BuildInfo::gitSha();
  if (strcmp(sha, "unknown") == 0) return false;
  snprintf(out, size, "/debug/%s-%.8s.log", prefix, sha);
  return true;
}
#endif

// Copies the whole ring to the file; 512 B chunk on the stack, no heap.
void dumpRing(const char* path) {
  HalFile file = Storage.open(path, O_WRONLY | O_CREAT | O_APPEND);
  if (!file) {
    LOG_ERR("SLPLOG", "open %s failed", path);
    return;
  }
  const uint32_t end = PsramLog::end();
  uint32_t cursor = PsramLog::oldest();
  char chunk[512];
  size_t n;
  while (cursor < end && (n = PsramLog::read(cursor, chunk, std::min<size_t>(sizeof(chunk), end - cursor))) > 0) {
    if (file.write(chunk, n) != n) {
      LOG_ERR("SLPLOG", "write %s failed", path);
      break;
    }
  }
  file.close();
}

void appendDebugLog() {
  size_t size = 0;
  if (HalFile file = Storage.open(DEBUG_LOG, O_RDONLY)) {
    size = file.fileSize();
    file.close();
  }
  if (size >= DEBUG_LOG_MAX_BYTES) {
    Storage.remove(OLD_DEBUG_LOG);
    if (!Storage.rename(DEBUG_LOG, OLD_DEBUG_LOG)) {
      LOG_ERR("SLPLOG", "rename %s failed", DEBUG_LOG);
      return;  // never past the limit
    }
  }
  dumpRing(DEBUG_LOG);
}
}  // namespace

namespace SleepLog {

void onSleep() {
#if CROSSDINK_PSRAM_LOG
  if (sleepRebootState == ARMED_MAGIC) return;
#endif
  if (SETTINGS.debugLogBeforeSleep) appendDebugLog();
#if CROSSDINK_PSRAM_LOG
  char path[48];
  if (!logPath(path, sizeof(path), "sleep") || Storage.exists(path)) return;
  Storage.ensureDirectoryExists("/debug");
  dumpRing(path);
#endif
}

#if CROSSDINK_PSRAM_LOG
void armSleepReboot() { sleepRebootState = ARMED_MAGIC; }

void restartIfArmed() {
  if (sleepRebootState != ARMED_MAGIC) return;
  sleepRebootState = 0;
  LOG_INF("SLPLOG", "Sleep-reboot: restarting instead of powering down");
  ESP.restart();
}
#endif

}  // namespace SleepLog

#endif
