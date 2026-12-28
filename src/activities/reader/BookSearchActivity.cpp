#include "BookSearchActivity.h"

#include <Epub.h>
#include <Epub/PsramWorker.h>
#include <GfxRenderer.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Logging.h>
#include <PerfLog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "FilenameFontSystem.h"
#include "MappedInputManager.h"
#include "TaskCores.h"
#include "components/TouchHeaderBackButton.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"

namespace fui = freeink::ui;

BookSearchActivity::BookSearchActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                       std::shared_ptr<Epub> epub, std::string query, BookSearchSelection& selection)
    : UiListActivity("BookSearch", renderer, mappedInput),
      epub(std::move(epub)),
      query(std::move(query)),
      selection(selection) {}

BookSearchActivity::~BookSearchActivity() {
  if (worker.done) vSemaphoreDelete(worker.done);
}

void BookSearchActivity::onEnter() {
  {
    RenderLock lock(*this);
    filenameFontSystem.refreshIfLoaded(renderer);
  }
  if (!selection.listHits.empty()) {
    scanner.hits.swap(selection.listHits);  // handed over again on the next pick
    state = State::Results;
  } else {
    state = epub && scanner.setQuery(query) && startWorker() ? State::Searching : State::Failed;
  }
  drawnMs = millis();
  UiListActivity::onEnter();
  if (state == State::Results) moveSelectionTo(std::clamp(selection.selected, 0, listCount() - 1));
}

// Main task, RenderLock held: nothing draws the list while it moves out.
void BookSearchActivity::onExit() {
  joinWorker();
  if (picked) selection.listHits.swap(scanner.hits);
  UiListActivity::onExit();
}

bool BookSearchActivity::startWorker() {
  constexpr uint32_t STACK_BYTES = 8192;
  if (!worker.done) worker.done = xSemaphoreCreateBinary();
  if (!worker.done) {
    LOG_ERR("SRCH", "OOM creating search semaphore");
    return false;
  }
  powerManager.beginBackgroundWork();
  // Set before the task can run: workerMain() reads it to decide how to exit.
  worker.psramStack = true;
  if (psramworker::start(workerMain, "BookSearch", STACK_BYTES, this, &worker.task, TaskCores::kWorker)) return true;
  worker.psramStack = false;
  if (xTaskCreatePinnedToCore(workerMain, "BookSearch", STACK_BYTES, this, 1, &worker.task, TaskCores::kWorker) ==
      pdPASS) {
    return true;
  }
  worker.task = nullptr;
  powerManager.endBackgroundWork();
  LOG_ERR("SRCH", "Cannot start search worker");
  return false;
}

// Bounded by one inflated chunk or one RenderLock try once cancelled. May run
// with the RenderLock held: the worker never blocks on it.
void BookSearchActivity::joinWorker() {
  if (!worker.task) return;
  worker.cancel.store(true, std::memory_order_relaxed);
  xSemaphoreTake(worker.done, portMAX_DELAY);
  if (worker.psramStack) psramworker::reap(worker.task);
  worker.task = nullptr;
}

void BookSearchActivity::workerMain(void* param) {
  auto* self = static_cast<BookSearchActivity*>(param);
  // cppcheck-suppress unreadVariable ; read only by LOG_DBG, compiled out in release
  const unsigned long start = millis();
  self->worker.failed = !self->searchBook();
  LOG_DBG("SRCH", "%u match(es) in %lums, stack left %u", static_cast<unsigned>(self->scanner.hits.size()),
          millis() - start, static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  self->worker.finished.store(true, std::memory_order_release);
  powerManager.endBackgroundWork();
  PerfLog::noteTaskExit("BookSearch");
  const bool parks = self->worker.psramStack;
  // The activity may be destroyed as soon as this is given (after reaping a parked task).
  xSemaphoreGive(self->worker.done);
  if (parks) psramworker::park();
  vTaskDelete(nullptr);
}

// Worker task. The chapter list is one shared, seek-based file, so it is read
// under the RenderLock; the chapters themselves are streamed without it.
bool BookSearchActivity::searchBook() {
  const auto withBookLock = [this](const auto& read) {
    while (!worker.cancel.load(std::memory_order_relaxed)) {
      RenderLock lock(20UL);
      if (!lock.ownsLock()) continue;
      read();
      return true;
    }
    return false;
  };

  int spineCount = 0;
  size_t bookSize = 0;
  if (!withBookLock([&] {
        spineCount = epub->getSpineItemsCount();
        bookSize = epub->getBookSize();
      })) {
    return false;
  }

  size_t scanned = 0;
  for (int spine = 0; spine < spineCount && !scanner.limitReached(); ++spine) {
    BookMetadataCache::SpineEntry entry;
    if (!withBookLock([&] { entry = epub->getSpineItem(spine); })) return false;

    const size_t firstHit = scanner.hits.size();
    scanner.beginChapter(static_cast<uint16_t>(spine));
    if (entry.href.empty() ||
        (!epub->readItemContentsToStream(entry.href, scanner, 1024, true, &worker.cancel) && !scanner.limitReached())) {
      if (!worker.cancel.load(std::memory_order_relaxed)) LOG_ERR("SRCH", "Cannot read chapter %d", spine);
      return false;
    }
    scanner.endChapter(entry.cumulativeSize > scanned ? entry.cumulativeSize - scanned : 0);
    scanned = entry.cumulativeSize;
    if (scanner.failed) {
      LOG_ERR("SRCH", "OOM allocating search results");
      return false;
    }

    if (scanner.hits.size() > firstHit) {
      float start = 0;
      float span = 0;
      // Book progress is linear within one spine, including location-based books.
      if (!withBookLock([&] {
            start = epub->calculateProgress(spine, 0);
            span = epub->calculateProgress(spine, 1) - start;
          })) {
        return false;
      }
      for (size_t i = firstHit; i < scanner.hits.size(); ++i) {
        auto& hit = scanner.hits[i];
        hit.tocIndex = entry.tocIndex;
        const long percent = std::lround((start + span * hit.chapterProgress) * 100.0f);
        hit.bookPercent = static_cast<uint8_t>(std::clamp(percent, 0L, 100L));
      }
    }
    const size_t percent =
        bookSize > 0 ? scanned * uint64_t{100} / bookSize : static_cast<size_t>(spine + 1) * 100 / spineCount;
    worker.percent.store(static_cast<uint8_t>(std::min<size_t>(percent, 100)), std::memory_order_relaxed);
  }
  return true;
}

void BookSearchActivity::onBackButton() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void BookSearchActivity::activateIndex(const int index) {
  selection.selected = index;
  picked = true;
  app.clearTapFlash();
  setResult(ActivityResult{});
  finish();
}

bool BookSearchActivity::handleButtons() {
  if (TouchHeaderBackButton::wasTapped(mappedInput, headerRect())) {
    onBackButton();
    return true;
  }
  return UiListActivity::handleButtons();
}

// While the worker runs this only polls, so Back always answers at once.
bool BookSearchActivity::handleCustomInput() {
  if (state == State::Results) return false;
  if (handleButtons()) return true;
  if (state != State::Searching) return true;

  if (worker.finished.load(std::memory_order_acquire)) {
    joinWorker();
    state = worker.failed ? State::Failed : State::Results;
    requestUpdate();
    return true;
  }
  // Each bar step costs a panel refresh; draw only visible progress.
  const uint8_t percent = worker.percent.load(std::memory_order_relaxed);
  const uint32_t sinceDraw = millis() - drawnMs;
  if (percent > drawnPercent && sinceDraw >= 350 && (percent >= drawnPercent + 5 || sinceDraw >= 1500)) {
    drawnPercent = percent;
    drawnMs = millis();
    requestUpdate();
  }
  return true;
}

Rect BookSearchActivity::headerRect() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  return TouchHeaderBackButton::headerRect(renderer, mappedInput, safe);
}

const char* BookSearchActivity::chapterTitle(const int16_t tocIndex) {
  if (tocIndex < 0) return nullptr;
  // Keep only recently drawn titles; a match in every chapter must not hold
  // the whole table of contents.
  auto& cached = titles[tocIndex % titles.size()];
  if (cached.index != tocIndex) {
    cached.index = tocIndex;
    const auto entry = epub->getTocItem(tocIndex);
    size_t length = std::min(entry.title.size(), sizeof(cached.title) - 1);
    while (length > 0 && length < entry.title.size() && (entry.title[length] & 0xC0) == 0x80) --length;
    std::memcpy(cached.title, entry.title.data(), length);
    cached.title[length] = '\0';
  }
  return cached.title[0] ? cached.title : nullptr;
}

void BookSearchActivity::provideRow(void* user, const uint16_t index, fui::ListItem& item) {
  auto* self = static_cast<BookSearchActivity*>(user);
  if (index >= self->scanner.hits.size()) return;
  const auto& hit = self->scanner.hits[index];
  snprintf(self->rowValue, sizeof(self->rowValue), "%u%%", static_cast<unsigned>(hit.bookPercent));
  item.label = hit.snippet;
  const char* title = self->chapterTitle(hit.tocIndex);
  item.subtitle = title ? title : tr(STR_UNKNOWN_CHAPTER);
  item.value = self->rowValue;
  item.actionValue = static_cast<int16_t>(index);
}

void BookSearchActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  setUiContentMargin(screen, renderer,
                     fui::Insets{static_cast<int16_t>(TouchHeaderBackButton::contentTop(renderer, mappedInput, safe.y)),
                                 static_cast<int16_t>(renderer.getScreenWidth() - safe.x - safe.width),
                                 static_cast<int16_t>(renderer.getScreenHeight() - safe.y - safe.height),
                                 static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  if (state != State::Results || scanner.hits.empty()) {
    const char* text = state == State::Searching ? tr(STR_SEARCHING_BOOK)
                       : state == State::Failed  ? tr(STR_SEARCH_FAILED)
                                                 : tr(STR_SEARCH_NO_MATCHES);
    screen.centeredText(text, screen.theme().bodyText);
    return;
  }
  FilenameUiFontScope fonts(target, renderer);
  auto props = makeUiListProps();
  props.rowProvider = &BookSearchActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(scanner.hits.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  // Two lines, so the searched word always shows.
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 2;
  props.subtitleText = screen.theme().smallText;
  syncListViewport(screen, props);
  screen.list(props);
}

void BookSearchActivity::drawChrome() {
  FilenameUiFontScope fonts(target, renderer);
  if (state != State::Results) {
    TouchHeaderBackButton::draw(renderer, target, headerRect(), tr(STR_SEARCH_BOOK), true);
    return;
  }
  char title[BookTextScanner::MAX_QUERY_BYTES + 24];
  snprintf(title, sizeof(title), "\xE2\x80\x9C%s\xE2\x80\x9D (%u%s)", query.c_str(),
           static_cast<unsigned>(scanner.hits.size()), scanner.limitReached() ? "+" : "");
  TouchHeaderBackButton::draw(renderer, target, headerRect(), title, true);
}

void BookSearchActivity::drawFooter() {
  if (state == State::Searching) {
    const int width = renderer.getScreenWidth() * 2 / 3;
    GUI.drawProgressBar(renderer,
                        Rect{(renderer.getScreenWidth() - width) / 2, renderer.getScreenHeight() * 5 / 8, width, 16},
                        worker.percent.load(std::memory_order_relaxed), 100);
  }
  const bool rows = listCount() > 0;
  const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), rows ? tr(STR_SELECT) : "",
                                            rows ? tr(STR_DIR_UP) : "", rows ? tr(STR_DIR_DOWN) : "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
}

void BookSearchActivity::render(RenderLock&& lock) {
  renderer.setRenderMode(GfxRenderer::BW);
  UiListActivity::render(std::move(lock));
}
