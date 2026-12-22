#include "ChargingBookPreparation.h"

#include <Arduino.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/home/BookActions.h"
#include "activities/reader/EpubReaderActivity.h"
#include "util/FolderBookIterator.h"
#include "util/SleepWakePolicy.h"
#include "util/WorkerTask.h"

namespace ChargingBookPreparation {
namespace {

// Left for reading progress, settings and downloads.
constexpr uint64_t MIN_FREE_BYTES = 32ULL * 1024 * 1024;
constexpr uint32_t STACK_BYTES = 24576;  // as the reader's draw-ahead task, which also opens and lays out

std::atomic<bool> stop{false};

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
  const unsigned long startMs = millis();
  const int built = EpubReaderActivity::prepareChapters(path, renderer, stop);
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

Result run(GfxRenderer& renderer) {
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  static WorkerTask worker;
  stop.store(false);
  LOG_INF("CHG", "Preparing books in %s", APP_STATE.chargePreparationFolder.c_str());
  // Internal stack: it loads fonts and books, which the PSRAM-stack tasks never do.
  if (!worker.start(prepareAll, &renderer, STACK_BYTES, "BookPrep", /*uiCore=*/true)) {
    LOG_ERR("CHG", "Could not start the preparation task");
    return Result::Done;
  }

  SleepWakePolicy::PowerWakeWatch powerWatch;
  while (worker.running()) {
    gpio.update();
    if (powerWatch.wakes(gpio.isPressed(HalGPIO::BTN_POWER) || gpio.wasPressed(HalGPIO::BTN_POWER),
                         gpio.getPowerButtonHeldTime(), SETTINGS.shortPowerPressWakes(),
                         CrossPointSettings::POWER_BUTTON_LONG_PRESS_MS)) {
      stop.store(true);
      // Between pages it stops within a page; opening a book or unpacking a chapter is cut off by
      // the restart instead, as a power loss would.
      constexpr uint32_t STOP_WAIT_MS = 500;
      if (!worker.join(STOP_WAIT_MS)) LOG_INF("CHG", "Waking without waiting for the preparation task");
      return Result::PowerPressed;
    }
    // Deep sleep unmounts the card, so the loop goes on until the task is off it.
    if (!stop.load() && !gpio.isUsbConnected()) {
      LOG_INF("CHG", "External power gone");
      stop.store(true);
    }
    delay(10);
  }
  worker.join();
  return Result::Done;
}

}  // namespace ChargingBookPreparation
