#include "ChargingBookPreparation.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <uzlib.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/home/BookActions.h"
#include "activities/reader/EpubReaderActivity.h"
#include "util/BuildInfo.h"
#include "util/FolderBookIterator.h"
#include "util/SleepWakePolicy.h"
#include "util/UnfinishedBooks.h"
#include "util/WorkerTask.h"

namespace ChargingBookPreparation {
namespace {

// Left for reading progress, settings and downloads.
constexpr uint64_t MIN_FREE_BYTES = 32ULL * 1024 * 1024;
constexpr uint32_t STACK_BYTES = 24576;  // as the reader's draw-ahead task, which also opens and lays out

// One charge status sample can blink off (a charger fault, the top-off at full); BatteryLog waits as long.
constexpr unsigned long POWER_GONE_MS = 5000;
// On battery, how long an open or unpack may still take; the limit of the sleep entry's own guard.
constexpr unsigned long STOP_LIMIT_MS = 30000;
// A key is waiting. Between pages the task stops within a page; opening a book or unpacking a chapter
// is cut off instead, as a power loss would.
constexpr uint32_t KEY_STOP_WAIT_MS = 500;
constexpr unsigned long CLOCK_CHORD_MS = 150;  // as HalGPIO::checkPageKeyWake

std::atomic<bool> stop{false};
WorkerTask worker;
RTC_NOINIT_ATTR UnfinishedBooks unfinishedBooks;

void stopForKey() {
  stop.store(true);
  if (!worker.join(KEY_STOP_WAIT_MS)) LOG_INF("CHG", "Not waiting for the preparation task");
  unfinishedBooks.finish();  // cut off by the user, not by a fault
}

bool cardHasRoom() {
  const uint64_t total = Storage.totalBytes();
  if (total == 0) return true;  // some cards cannot report it; a failed write only drops that chapter
  const uint64_t used = Storage.usedBytes();
  if (total > used && total - used >= MIN_FREE_BYTES) return true;
  LOG_ERR("CHG", "Card nearly full; preparation stopped");
  return false;
}

void prepareBook(GfxRenderer& renderer, const std::string& path) {
  if (stop.load() || !FsHelpers::hasEpubExtension(path) || !Storage.exists(path.c_str()) ||
      BookActions::isListedBookCompleted(path)) {
    return;
  }
  if (!unfinishedBooks.start(uzlib_crc32(path.data(), static_cast<unsigned int>(path.size()), 0))) {
    LOG_INF("CHG", "Skipped, a preparation of it crashed or hung: %s", path.c_str());
    return;
  }
  const unsigned long startMs = millis();
  const int built = EpubReaderActivity::prepareChapters(path, renderer, stop);
  unfinishedBooks.finish();
  if (built == 0) return;
  LOG_INF("CHG", "Prepared %d chapter(s) in %lu ms: %s", built, millis() - startMs, path.c_str());
  if (!cardHasRoom()) stop.store(true);
}

void prepareAll(void* ctx) {
  auto& renderer = *static_cast<GfxRenderer*>(ctx);
  // The framebuffer still holds the sleep screen.
  GfxRenderer::FrameBufferLoanBlock noLoans;
  // A book's own font settings are loaded here; a font repair must not save them as the global ones.
  sdFontSystem.setSettingsPersistenceCallback([](void*) {}, nullptr);

  std::vector<std::string> first;
  first.reserve(1 + RecentBooksStore::MAX_RECENT_BOOKS);
  first.push_back(APP_STATE.openEpubPath);
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    if (book.path != APP_STATE.openEpubPath) first.push_back(book.path);
  }
  if (!cardHasRoom()) stop.store(true);
  for (const auto& path : first) prepareBook(renderer, path);

  // shortcut: every charge checks each chapter's cache header again, keep a list of prepared books if a big
  // library makes that slow.
  FolderBookIterator folder(APP_STATE.chargePreparationFolder, FolderBookIterator::OverLimit::Skip);
  std::string path;
  while (!stop.load()) {
    const auto step = folder.next(path);
    if (step == FolderBookIterator::Result::Done || step == FolderBookIterator::Result::Error) break;
    if (step == FolderBookIterator::Result::Book && std::find(first.begin(), first.end(), path) == first.end()) {
      prepareBook(renderer, path);
    }
    delay(1);
  }
  sdFontSystem.setSettingsPersistenceCallback(nullptr, nullptr);
  LOG_INF("CHG", "Preparation %s", stop.load() ? "stopped" : "finished");
}

}  // namespace

bool enabled() { return !APP_STATE.chargePreparationFolder.empty() && psramHeapAvailable(); }

bool busy() { return worker.running(); }

Result run(GfxRenderer& renderer) {
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  stop.store(false);
  const char* build = BuildInfo::buildTime();
  unfinishedBooks.begin(uzlib_crc32(build, static_cast<unsigned int>(strlen(build)), 0));
  LOG_INF("CHG", "Preparing books in %s", APP_STATE.chargePreparationFolder.c_str());
  // Internal stack: it loads fonts and books, which the PSRAM-stack tasks never do.
  if (!worker.start(prepareAll, &renderer, STACK_BYTES, "BookPrep", /*uiCore=*/true)) {
    LOG_ERR("CHG", "Could not start the preparation task");
    return Result::Done;
  }

  // Before the first update: still the keys as the sleep entry last saw them.
  SleepWakePolicy::PowerWakeWatch powerWatch(gpio.isPressed(HalGPIO::BTN_POWER));
  SleepWakePolicy::PowerWakeWatch chordWatch(gpio.isPressed(HalGPIO::BTN_UP) || gpio.isPressed(HalGPIO::BTN_DOWN));
  unsigned long powerSeenMs = millis();
  while (worker.running()) {
    gpio.update();
    if (powerWatch.wakes(gpio.isPressed(HalGPIO::BTN_POWER) || gpio.wasPressed(HalGPIO::BTN_POWER),
                         gpio.getPowerButtonHeldTime(), SETTINGS.shortPowerPressWakes(),
                         CrossPointSettings::POWER_BUTTON_LONG_PRESS_MS)) {
      stopForKey();
      return Result::PowerPressed;
    }
    if (BoardConfig::isX4Pro() && chordWatch.wakes(gpio.isPressed(HalGPIO::BTN_UP) && gpio.isPressed(HalGPIO::BTN_DOWN),
                                                   gpio.getHeldTime(), false, CLOCK_CHORD_MS)) {
      stopForKey();
      return Result::ClockChord;
    }
    const unsigned long now = millis();
    if (gpio.isUsbConnected()) powerSeenMs = now;
    if (!stop.load() && now - powerSeenMs >= POWER_GONE_MS) {
      LOG_INF("CHG", "External power gone");
      stop.store(true);
    }
    // Deep sleep unmounts the card, so the loop goes on until the task is off it; a task that hangs
    // must not keep the reader awake on battery. Its book stays marked and is passed over next time.
    if (now - powerSeenMs >= POWER_GONE_MS + STOP_LIMIT_MS) {
      LOG_ERR("CHG", "The preparation task did not stop");
      return Result::Done;
    }
    delay(10);
  }
  worker.join();
  return Result::Done;
}

}  // namespace ChargingBookPreparation
