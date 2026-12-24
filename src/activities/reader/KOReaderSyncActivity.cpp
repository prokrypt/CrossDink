#include "KOReaderSyncActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <new>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "Epub/EpubRenderMode.h"
#include "Epub/Section.h"
#include "EpubReaderActivity.h"
#include "EpubReaderUtils.h"
#include "HalClock.h"
#include "KOReaderCredentialStore.h"
#include "KOReaderDocumentId.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "SdCardFontSystem.h"
#include "SilentRestart.h"
#include "activities/ActivityManager.h"
#include "activities/home/RecentBookProgress.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/ProgressSyncComparison.h"
#include "components/TouchActionButtons.h"
#include "components/TouchHeaderBackButton.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/WifiUtils.h"
#include "sync/BookSyncFile.h"
#include "sync/SyncParked.h"
#include "sync/SyncPending.h"
#include "util/WorkerTask.h"

namespace {
TouchActionButtons::Layout bottomActionLayout(const Rect& screen, const ThemeMetrics& metrics,
                                              const uint8_t buttonCount) {
  const int totalHeight =
      TouchActionButtons::kDefaultHeight * buttonCount + TouchActionButtons::kDefaultGap * (buttonCount - 1);
  const Rect container{screen.x + metrics.contentSidePadding,
                       screen.y + screen.height - metrics.verticalSpacing - totalHeight,
                       std::max(1, screen.width - metrics.contentSidePadding * 2), totalHeight};
  return TouchActionButtons::vertical(container, buttonCount);
}

std::string calculateDocumentHashForMethod(const std::string& path, const DocumentMatchMethod method) {
  return method == DocumentMatchMethod::FILENAME ? KOReaderDocumentId::calculateFromFilename(path)
                                                 : KOReaderDocumentId::calculate(path);
}

DocumentMatchMethod alternateMatchMethod(const DocumentMatchMethod method) {
  return method == DocumentMatchMethod::FILENAME ? DocumentMatchMethod::BINARY : DocumentMatchMethod::FILENAME;
}

const char* matchMethodName(const DocumentMatchMethod method) {
  return method == DocumentMatchMethod::FILENAME ? "filename" : "binary";
}

// TLS runs with setInsecure(), so the clock only matters for timestamps; the
// Wi-Fi join already syncs an untrusted clock. Returns true when NTP ran.
bool syncTimeWithNTP() {
#ifndef SIMULATOR
  if (halClock.hasTrustedDateTime()) return false;
  if (!halClock.syncSystemTimeFromNTP()) {
    LOG_DBG("KOSync", "NTP sync unavailable, using fallback");
  }
  return true;
#else
  return false;
#endif
}

// wolfSSL handshake plus HTTPClient, as for the OPDS downloader (14 KB; SP math
// is no longer built small). Internal RAM, held only while a request runs.
constexpr uint32_t NET_TASK_STACK_BYTES = 14 * 1024;

// Drops the radio while the result shows; leaveNetworkInPlace() does the full
// teardown on exit, so no settle delays here.
void wifiOff() {
  KOReaderSyncClient::endSession();
  if (keepWifiForRemote()) return;  // the Goodies remote's link
  WiFi.disconnect(false);
  WiFi.mode(WIFI_OFF);
}
// One sync request at a time. Static, not a member: a request abandoned at
// sleep keeps writing here after the activity is gone (deep sleep follows, so
// no later job reuses it).
enum class NetJobKind : uint8_t { Fetch, Upload, Extras };
struct NetJob {
  NetJobKind kind = NetJobKind::Fetch;
  DocumentMatchMethod method = DocumentMatchMethod::FILENAME;  // logs only
  std::string hash;
  std::string altHash;          // empty: no alternate probe
  KOReaderProgress progress{};  // Fetch: primary result; Upload: what to send
  KOReaderProgress altProgress{};
  KOReaderSyncClient::Error result = KOReaderSyncClient::OK;
  KOReaderSyncClient::Error altResult = KOReaderSyncClient::NOT_FOUND;
  // Extras: one book's stats and clippings, plus overall stats when asked.
  std::string path;
  bool includeGlobal = false;
  ReadingSyncUpload::GlobalStatsStep globalFailedStep = ReadingSyncUpload::GlobalStatsStep::None;
  ReadingSyncUpload::ExtrasResult extras{};
  StatsUploadClient::Result global = StatsUploadClient::Result::Skipped;
  int globalHttpCode = 0;
  uint32_t elapsedMs = 0;
};
NetJob netJob;
WorkerTask netTask;
// Main loop sets it when the user leaves; the worker's clipping exchange stops between requests.
std::atomic<bool> netJobCancel{false};

void runNetJob() {
  NetJob& job = netJob;
  const unsigned long start = millis();
  // One request on a fresh connection after a transport failure: a GET once
  // hung 8 s after a good handshake (http=-1) and the user's retry right after
  // took 1.2 s. The failed connection is already closed (releaseClient).
  const auto retriedOnce = [](const char* what, auto&& request) {
    KOReaderSyncClient::Error result = request();
    if (result == KOReaderSyncClient::NETWORK_ERROR) {
      LOG_INF("KOSync", "%s failed (http=%d); retrying once", what, KOReaderSyncClient::lastHttpCode);
      result = request();
    }
    return result;
  };
  if (job.kind == NetJobKind::Extras) {
    if (job.includeGlobal) {
      job.global = ReadingSyncUpload::globalStats(&job.globalFailedStep);
      job.globalHttpCode = StatsUploadClient::lastHttpCode;
    }
    job.extras = ReadingSyncUpload::extras(job.path, job.hash, [](void*) { return netJobCancel.load(); }, nullptr);
  } else if (job.kind == NetJobKind::Upload) {
    job.result = retriedOnce("Upload", [&job]() { return KOReaderSyncClient::updateProgress(job.progress); });
  } else {
    job.result =
        retriedOnce("Get progress", [&job]() { return KOReaderSyncClient::getProgress(job.hash, job.progress); });
    LOG_DBG("KOSync", "Primary remote (%s): result=%d http=%d doc=%s remote=%.6f xpath=%s", matchMethodName(job.method),
            job.result, KOReaderSyncClient::lastHttpCode, job.hash.c_str(), job.progress.percentage,
            job.progress.progress.c_str());
    // A network or auth failure would fail the alternate probe too; skip its handshake.
    if (!job.altHash.empty() && job.result != KOReaderSyncClient::NETWORK_ERROR &&
        job.result != KOReaderSyncClient::AUTH_FAILED && job.result != KOReaderSyncClient::LOW_MEMORY) {
      job.altResult = KOReaderSyncClient::getProgress(job.altHash, job.altProgress);
      LOG_DBG("KOSync", "Alternate remote (%s): result=%d http=%d doc=%s remote=%.6f xpath=%s",
              matchMethodName(alternateMatchMethod(job.method)), job.altResult, KOReaderSyncClient::lastHttpCode,
              job.altHash.c_str(), job.altProgress.percentage, job.altProgress.progress.c_str());
    }
  }
  job.elapsedMs = millis() - start;
}
}  // namespace

void KOReaderSyncActivity::ensureEpubLoaded() {
  if (!epub) {
    epub = std::make_shared<Epub>(epubPath, "/.crossdink");
    epub->setupCacheDir();
    // Load metadata only (no CSS needed for progress mapping, don't rebuild if cache is missing).
    if (!epub->load(false, true, Epub::XLocationLoadMode::Immediate, true)) {
      LOG_ERR("KOSync", "Failed to load epub for progress mapping");
      epub.reset();
      return;
    }
    // Kept for failure screens, which may show after the EPUB is released.
    if (bookTitle.empty()) bookTitle = epub->getTitle();
  }
}

bool KOReaderSyncActivity::ensureLocalProgressLoaded() {
  if (!localProgressDeferred) return localProgress.valid;

  ensureEpubLoaded();
  if (!epub) return false;

  EpubReaderUtils::Progress progress;
  if (EpubReaderUtils::loadProgress(*epub, progress, "KOSync")) {
    currentSpineIndex = progress.spineIndex;
    currentPage = progress.pageNumber;
    if (progress.hasPageCount) totalPagesInSpine = std::max(1, progress.pageCount);
  } else {
    // Page 1 below only gives the server's position something to compare with.
    LOG_ERR("KOSync", "No readable saved position; this sync can only download");
    savedPositionMissing = true;
  }

  if (currentSpineIndex < 0 || currentSpineIndex >= epub->getSpineItemsCount()) currentSpineIndex = 0;
  CrossPointPosition localPos = {currentSpineIndex, currentPage, totalPagesInSpine};
  if (progress.hasVisibleTextOffset) {
    localPos.visibleTextOffset = progress.visibleTextOffset;
    localPos.hasVisibleTextOffset = true;
  }
  const PositionCoordinateSpace coordinateSpace = primaryMatchMethod == DocumentMatchMethod::FILENAME
                                                      ? PositionCoordinateSpace::SourceDocument
                                                      : PositionCoordinateSpace::CurrentDocument;
  localProgress = ProgressMapper::toKOReader(epub, localPos, coordinateSpace);
  localCachePath = epub->getCachePath();
  localBp = RecentBookProgress::basisPoints(*epub, currentSpineIndex, currentPage, totalPagesInSpine);
  const int tocIdx = epub->getTocIndexForSpineIndex(currentSpineIndex);
  localChapterName = tocIdx >= 0 ? epub->getTocItem(tocIdx).title : "";
  localProgressDeferred = false;
  return localProgress.valid;
}

void KOReaderSyncActivity::saveProgressAndReturn(const CrossPointPosition& position) {
  // epub is guaranteed non-null here: ensureEpubLoaded() was called in performSync() before
  // SHOWING_RESULT state is entered, and this method is only called from that state.
  assert(epub);
  // A bulk sync's Exit must not still change this book's saved position.
  if (batchExitRequested()) {
    exitBatch();
    return;
  }
  const int pageCount = std::max(position.totalPages, position.pageNumber + 1);
  if (pageCount != position.totalPages) {
    LOG_DBG("KOSync", "Adjusted remote page count before save: page=%d count=%d -> %d", position.pageNumber,
            position.totalPages, pageCount);
  }
  const std::optional<uint32_t> visibleTextOffset =
      position.hasVisibleTextOffset ? std::optional<uint32_t>(position.visibleTextOffset) : std::nullopt;
  if (!EpubReaderUtils::saveProgress(*epub, position.spineIndex, position.pageNumber, pageCount, visibleTextOffset)) {
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = tr(STR_SYNC_SD_ERROR);
    }
    requestUpdate(true);
    return;
  }
  RecentBookProgress::saveCachedEpubPercent(*epub, position.spineIndex, position.pageNumber, pageCount);
  RecentBookProgress::noteSynced(
      epub->getCachePath(), RecentBookProgress::basisPoints(*epub, position.spineIndex, position.pageNumber, pageCount),
      false);
  progressSucceeded = true;
  uploadExtras(AfterExtras::ReturnToSource);
}

void KOReaderSyncActivity::returnToSource() {
  if (folderSync) {
    if (netTask.running()) {
      exitRequested = true;  // pollNetJob() exits once the request ends
      netJobCancel = true;
      return;
    }
    if (syncSucceeded) {
      setResult(syncResult());
    } else {
      ActivityResult result;
      result.isCancelled = true;
      setResult(std::move(result));
    }
    finish();
    return;
  }
  if (netTask.running()) {
    abandonNetJob = true;
    netJobCancel = true;
  }
  activityManager.goToReader(epubPath, false, false, true);
}

void KOReaderSyncActivity::skipBook() {
  LOG_INF("KOSync", "Skipping bulk sync book: %s", epubPath.c_str());
  // Stats and clippings do not depend on the progress choice.
  uploadExtras(AfterExtras::Skip);
}

void KOReaderSyncActivity::deferChoice() {
  LOG_INF("KOSync", "Conflict kept for the end of the bulk sync: %s", epubPath.c_str());
  // Stats and clippings do not depend on the choice.
  uploadExtras(AfterExtras::Defer);
}

void KOReaderSyncActivity::finishFailed() {
  LOG_INF("KOSync", "Bulk sync book failed: %s (%s)", epubPath.c_str(), statusMessage.c_str());
  parkRemote();
  ProgressSyncResult result = syncResult();
  result.progressFailed = progressFailed;
  result.reason = std::move(statusMessage);
  setResult(std::move(result));
  finish();
}

void KOReaderSyncActivity::parkRemote() {
  // Keep the remote position this book was not reconciled with, so a later
  // push compares with it instead of overwriting it. (A pulled change is
  // parked by the bulk sync itself.)
  if (progressOnly || documentHash.empty() || remoteProgress.progress.empty()) return;
  KOReaderProgressChange kept;
  kept.document = documentHash;
  kept.percentage = remoteProgress.percentage;
  kept.progress = remoteProgress.progress;
  kept.position = remoteProgress.position;
  kept.device = remoteProgress.device;
  kept.timestamp = remoteProgress.timestamp;
  if (!SyncParked::park(kept)) LOG_ERR("KOSync", "Cannot keep the remote position: %s", epubPath.c_str());
}

void KOReaderSyncActivity::exitBatch() {
  if (exitingBatch) return;  // Already finishing; never set a second result.
  LOG_INF("KOSync", "Bulk sync exited at: %s", epubPath.c_str());
  exitingBatch = true;
  mappedInput.suppressNextBackRelease();
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

ProgressSyncResult KOReaderSyncActivity::syncResult() const {
  ProgressSyncResult result{syncSucceeded,
                            progressSucceeded,
                            extrasResult.stats == StatsUploadClient::Result::Ok,
                            extrasResult.clippings == StatsUploadClient::Result::Ok,
                            StatsUploadClient::failed(extrasResult.stats),
                            StatsUploadClient::failed(extrasResult.clippings)};
  result.title = bookTitle;
  return result;
}

void KOReaderSyncActivity::drawExtrasResults(const Rect textArea, int y, const bool withProgress) const {
  const auto drawRow = [&](const char* title, const char* status) {
    y += UITheme::drawCenteredStatusRow(renderer, textArea, UI_10_FONT_ID, y, title, status) + 8;
  };
  if (withProgress) {
    drawRow(tr(STR_STATS_PROGRESS_LBL), progressSucceeded ? tr(STR_DONE)
                                        : progressFailed  ? tr(STR_SYNC_FAILED_MSG)
                                                          : tr(STR_NONE_OPT));
  }
  // Folder runs report overall stats once in their own summary, not per book.
  if (includeGlobalStats) {
    char status[128];
    drawRow(tr(STR_ALL_TIME_STATS), ReadingSyncUpload::globalStatusLabel(status, sizeof(status), globalStatsResult,
                                                                         globalStatsFailedStep, globalStatsHttpCode));
  }
  char detail[128];
  drawRow(tr(STR_READING_STATS), ReadingSyncUpload::statusLabel(detail, sizeof(detail), extrasResult.stats, false,
                                                                extrasResult.statsHttpCode));
  drawRow(tr(STR_CLIPPINGS), ReadingSyncUpload::statusLabel(detail, sizeof(detail), extrasResult.clippings, true,
                                                            extrasResult.clippingsHttpCode));
}

void KOReaderSyncActivity::uploadExtras(const AfterExtras next) {
  afterExtras = next;
  // The bulk sync's push sends a pulled book's stats and clippings; a book
  // whose extras already ran goes on only if they succeeded.
  if (progressOnly) {
    continueAfterExtras();
    return;
  }
  if (extrasAttempted) {
    if (!StatsUploadClient::failed(globalStatsResult) && extrasResult.success()) continueAfterExtras();
    return;
  }
  if (batchExitRequested()) {
    exitBatch();
    return;
  }
  extrasAttempted = true;
  if (!KOREADER_STORE.getSyncStats() && !KOREADER_STORE.getSyncClippings()) {
    continueAfterExtras();
    return;
  }
  {
    RenderLock lock(*this);
    state = UPLOADING;
    statusMessage = tr(STR_LOADING);
  }
  epub.reset();  // TLS needs the heap; nothing below reads the book
  requestUpdate(true);
  netJob = NetJob{};
  netJob.kind = NetJobKind::Extras;
  netJob.path = epubPath;
  netJob.hash = documentHash;
  netJob.includeGlobal = includeGlobalStats && KOREADER_STORE.getSyncStats();
  startNetJob();
}

void KOReaderSyncActivity::finishExtras() {
  logSyncTiming();
  globalStatsResult = netJob.global;
  globalStatsFailedStep = netJob.globalFailedStep;
  globalStatsHttpCode = netJob.globalHttpCode;
  extrasResult = netJob.extras;
  if (!StatsUploadClient::failed(globalStatsResult) && extrasResult.success()) {
    continueAfterExtras();
    return;
  }
  if (afterExtras == AfterExtras::ShowFailure) {
    continueAfterExtras();  // the progress failure stays the headline
    return;
  }
  if (!folderSync) wifiOff();
  {
    RenderLock lock(*this);
    state = SYNC_FAILED;
    char detail[128];
    const bool statsFailed = StatsUploadClient::failed(extrasResult.stats);
    statusMessage = StatsUploadClient::formatResult(
        detail, sizeof(detail), statsFailed ? extrasResult.stats : extrasResult.clippings,
        statsFailed ? extrasResult.statsHttpCode : extrasResult.clippingsHttpCode);
    if (StatsUploadClient::failed(globalStatsResult))
      statusMessage = ReadingSyncUpload::globalStatusLabel(detail, sizeof(detail), globalStatsResult,
                                                           globalStatsFailedStep, globalStatsHttpCode);
  }
  requestUpdate(true);
}

void KOReaderSyncActivity::continueAfterExtras() {
  switch (afterExtras) {
    case AfterExtras::ReturnToSource:
      syncSucceeded = true;
      returnToSource();
      return;
    case AfterExtras::SyncComplete:
    case AfterExtras::UploadComplete:
      syncSucceeded = true;
      if (folderSync) {
        returnToSource();
        return;
      }
      if (afterExtras == AfterExtras::UploadComplete) wifiOff();
      {
        RenderLock lock(*this);
        state = afterExtras == AfterExtras::SyncComplete ? SYNC_COMPLETE : UPLOAD_COMPLETE;
      }
      if (afterExtras == AfterExtras::SyncComplete || smartSyncEnabled()) markAutoReturn();
      requestUpdate(true);
      return;
    case AfterExtras::Skip:
    case AfterExtras::Defer: {
      parkRemote();
      ProgressSyncResult result = syncResult();
      (afterExtras == AfterExtras::Skip ? result.skipped : result.deferred) = true;
      setResult(std::move(result));
      finish();
      return;
    }
    case AfterExtras::ShowFailure: {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      statusMessage = std::move(progressError);
    }
      requestUpdate(true);
      return;
  }
}

void KOReaderSyncActivity::startNetJob() {
  netJobPending = true;
  netJobCancel = false;
  if (netTask.start(
          [](void*) {
            runNetJob();
            LOG_DBG("KOSync", "net task stack free min=%u of %u",
                    static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                    static_cast<unsigned>(NET_TASK_STACK_BYTES));
          },
          // Wi-Fi is up before any job (no radio start or NVS write), so the
          // stack can go to PSRAM as KOSyncAuto's does; TLS keeps the internal heap.
          nullptr, NET_TASK_STACK_BYTES, "KOSyncNet", false,
          hasActiveStationWifiConnection() ? WorkerTask::Stack::Psram : WorkerTask::Stack::Internal)) {
    return;
  }
#ifndef SIMULATOR
  LOG_ERR("KOSync", "Net task could not start; running request on the main loop");
#endif
  runNetJob();  // loop() picks the result up on its next pass
}

void KOReaderSyncActivity::pollNetJob() {
  if (!netJobPending || netTask.running()) return;
  netJobPending = false;
  if (batchExitRequested()) {
    logSyncTiming();
    exitBatch();
    return;
  }
  if (netJob.kind == NetJobKind::Extras) {
    finishExtras();
    return;
  }
  if (netJob.kind == NetJobKind::Upload) {
    finishUpload();
    return;
  }
  finishSync();
  if (!netJobPending) logSyncTiming();  // an upload logs the run itself
}

bool KOReaderSyncActivity::consumeInitialConfirmRelease() {
  if (!lockInitialConfirmRelease) {
    return false;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
      !mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
    lockInitialConfirmRelease = false;
  }
  return true;
}

bool KOReaderSyncActivity::smartSyncEnabled() const {
  return KOREADER_STORE.getSyncBehavior() == KOReaderSyncBehavior::SMART;
}

void KOReaderSyncActivity::logSyncTiming() {
  if (timing.start == 0) return;
  LOG_INF("SYNC", "t wifi=%u ntp=%u get=%u put=%u total=%lu", static_cast<unsigned>(timing.wifi),
          static_cast<unsigned>(timing.ntp), static_cast<unsigned>(timing.get), static_cast<unsigned>(timing.put),
          millis() - timing.start);
  timing = SyncTiming{};
}

void KOReaderSyncActivity::markAutoReturn() { autoReturnAt = millis() + AUTO_RETURN_DELAY_MS; }

void KOReaderSyncActivity::completeAlreadySynced() {
  RecentBookProgress::noteSynced(localCachePath, localBp, false);
  progressSucceeded = true;
  uploadExtras(AfterExtras::SyncComplete);
}

void KOReaderSyncActivity::onWifiSelectionComplete(const bool success) {
  if (!success) {
    LOG_DBG("KOSync", "WiFi connection failed, exiting");
    returnToSource();
    return;
  }

  if (timing.start != 0) timing.wifi = millis() - timing.start;
  WiFi.setSleep(false);
  LOG_DBG("KOSync", "WiFi sleep disabled for sync");

  sdFontSystem.releaseForNetwork(renderer);

  // One status screen for the whole fetch; each extra screen is a panel refresh.
  {
    RenderLock lock(*this);
    state = SYNCING;
    statusMessage = tr(STR_FETCH_PROGRESS);
  }
  requestUpdate(true);

  // The folder batch synchronizes time once, with its first book.
  const unsigned long ntpStart = millis();
  if ((!folderSync || includeGlobalStats) && syncTimeWithNTP()) timing.ntp = millis() - ntpStart;

  // GET, the alternate GET and the PUT reuse one TLS connection.
  KOReaderSyncClient::beginSession();
  performSync();
  if (!netJobPending) logSyncTiming();  // failed before any request
}

void KOReaderSyncActivity::performSync() {
  const DocumentMatchMethod primaryMethod = primaryMatchMethod;
  remoteMatchMethod = primaryMethod;
  // The configured method goes through the book's sync record, which caches
  // the id and records the book in sync_ids.bin for the progress pull.
  documentHash = primaryMethod == KOREADER_STORE.getMatchMethod()
                     ? BookSyncFile::documentId(epubPath)
                     : calculateDocumentHashForMethod(epubPath, primaryMethod);
  if (documentHash.empty()) {
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = tr(STR_HASH_FAILED);
    }
    requestUpdate(true);
    return;
  }
  primaryHash = documentHash;

  // In smart mode, also probe the alternate document-id method and use the
  // furthest remote state found. This avoids a stale local upload when another
  // KOReader device synced the same book with a different matching method.
  netJob = NetJob{};
  netJob.method = primaryMethod;
  netJob.hash = documentHash;
  if (injectedRemote) {
    // A pulled change: the feed already delivered the remote position.
    netJob.progress = std::move(*injectedRemote);
    injectedRemote.reset();
    finishSync();
    return;
  }
  // A bulk sync matches under the configured method only, like the pull does.
  if (smartSyncEnabled() && !folderSync) {
    netJob.altHash = calculateDocumentHashForMethod(epubPath, alternateMatchMethod(primaryMethod));
    if (netJob.altHash == documentHash) netJob.altHash.clear();
  }
  startNetJob();
}

void KOReaderSyncActivity::finishSync() {
  NetJob& job = netJob;
  timing.get = job.elapsedMs;
  auto result = job.result;
  remoteProgress = std::move(job.progress);
  if (job.altResult == KOReaderSyncClient::OK &&
      (result == KOReaderSyncClient::NOT_FOUND || job.altProgress.percentage > remoteProgress.percentage)) {
    documentHash = std::move(job.altHash);
    remoteProgress = std::move(job.altProgress);
    remoteMatchMethod = alternateMatchMethod(primaryMatchMethod);
    result = KOReaderSyncClient::OK;
  }

  // A minimal network boot intentionally reaches this point without loading the EPUB.
  // Reconstruct local progress only after all remote TLS probes have completed.
  if (!ensureLocalProgressLoaded()) {
    LOG_ERR("KOSync", "Failed to reconstruct local progress after network boot");
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = localProgress.needsReoptimization ? tr(STR_SYNC_REOPTIMIZE_REQUIRED)
                                                        : tr(STR_SYNC_LOCAL_POSITION_UNAVAILABLE);
    }
    requestUpdate(true);
    return;
  }

  if (result == KOReaderSyncClient::NOT_FOUND) {
    // Nothing to conflict with: a bulk sync never asks.
    if (smartSyncEnabled() || folderSync) {
      LOG_DBG("KOSync", "Smart sync: no remote progress found for known document hashes; uploading local %.6f",
              localProgress.percentage);
      performUpload();
      return;
    }

    // No remote progress - offer to upload
    {
      RenderLock lock(*this);
      state = NO_REMOTE_PROGRESS;
      hasRemoteProgress = false;
    }
    requestUpdate(true);
    return;
  }

  if (result != KOReaderSyncClient::OK) {
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = KOReaderSyncClient::errorString(result);
    }
    requestUpdate(true);
    return;
  }

  hasRemoteProgress = true;

  if (!mapRemoteProgress(epub, renderer, remoteProgress, remoteMatchMethod, currentSpineIndex, totalPagesInSpine,
                         remotePosition)) {
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      // Re-optimizing helps only when this EPUB has no source map at all.
      statusMessage =
          epub->requiresSourceSpineMap() ? tr(STR_SYNC_REOPTIMIZE_REQUIRED) : tr(STR_SYNC_REMOTE_POSITION_UNAVAILABLE);
    }
    requestUpdate(true);
    return;
  }

  if (smartSyncEnabled()) {
    const float delta = localProgress.percentage - remoteProgress.percentage;
    LOG_DBG("KOSync", "Smart decision: doc=%s local=%.6f remote=%.6f delta=%.6f remoteXpath=%s mapped=%d/%d",
            documentHash.c_str(), localProgress.percentage, remoteProgress.percentage, delta,
            remoteProgress.progress.c_str(), remotePosition.spineIndex, remotePosition.pageNumber);
    if (sameReadingProgress(localProgress.percentage, remoteProgress.percentage)) {
      completeAlreadySynced();
      return;
    }

    if (delta > 0) {
      // Alternate hashes are only probes for newer remote state. Keep uploads
      // on the user's configured matching method so its primary record heals.
      documentHash = primaryHash;
      performUpload();
      return;
    }

    saveProgressAndReturn(remotePosition);
    return;
  }
  if (folderSync) {
    // Matching positions are not a conflict in a bulk sync either.
    if (sameReadingProgress(localProgress.percentage, remoteProgress.percentage)) {
      completeAlreadySynced();
      return;
    }
    if (background) {
      deferChoice();
      return;
    }
  }
  // The badge keeps showing the server ahead if the user leaves without applying it.
  if (remoteProgress.percentage - localProgress.percentage > 0.001f) {  // Smart Sync's epsilon
    RecentBookProgress::noteSynced(localCachePath, localBp, true, remoteProgress.percentage);
  }
  {
    RenderLock lock(*this);
    state = SHOWING_RESULT;

    // Default to the option that corresponds to the furthest progress
    if (localProgress.percentage > remoteProgress.percentage) {
      selectedOption = 1;  // Upload local progress
    } else {
      selectedOption = 0;  // Apply remote progress
    }
  }
  requestUpdate(true);
}

bool KOReaderSyncActivity::sameReadingProgress(const float reader, const float server) {
  return std::fabs(reader - server) <= 0.001f;  // 0.1 percentage points
}

bool KOReaderSyncActivity::mapRemoteProgress(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer,
                                             const KOReaderProgress& remote, const DocumentMatchMethod method,
                                             const int currentSpine, const int totalPages,
                                             CrossPointPosition& remotePosition, const bool requireSavedCoordinate) {
  const PositionCoordinateSpace remoteCoordinateSpace = method == DocumentMatchMethod::FILENAME
                                                            ? PositionCoordinateSpace::SourceDocument
                                                            : PositionCoordinateSpace::CurrentDocument;
  // The reader keeps portrait and landscape section caches apart, and this
  // screen's orientation need not be the book's.
  const bool landscapeLayout = EpubReaderActivity::bookUsesLandscapeLayout(*epub);
  const auto renderMode = static_cast<EpubRenderMode>(EpubReaderActivity::loadBookRenderMode(*epub));
  const char* cacheSuffix = sectionCacheSuffixForRenderMode(renderMode);
  bool usedRichPosition = false;
  // The client only accepts rich positions from the official CrossPoint Sync server.
  // Filename matching still needs source-document mapping because optimized books can diverge.
  if (remoteCoordinateSpace == PositionCoordinateSpace::CurrentDocument && remote.position.has_value()) {
    const auto richMapped =
        ProgressMapper::fromRichPosition(epub, *remote.position, renderer, cacheSuffix, landscapeLayout);
    if (richMapped.has_value()) {
      remotePosition = *richMapped;
      usedRichPosition = true;
    }
  }
  if (!usedRichPosition) {
    const KOReaderPosition koPos = {remote.progress, remote.percentage};
    remotePosition = ProgressMapper::toCrossPoint(epub, koPos, currentSpine, totalPages, remoteCoordinateSpace);
  }
  if (!remotePosition.valid) return false;
  if (requireSavedCoordinate && !usedRichPosition && !remotePosition.hasVisibleTextOffset) {
    LOG_ERR("KOSync", "Remote position has no usable recovery coordinate");
    return false;
  }

  // Refine page using the content-offset LUT first, then structural anchors.
  // A partial cache deliberately returns no page for an offset outside its
  // watermark; preserving that offset lets the reader index through to it.
  if (!usedRichPosition && (remotePosition.hasVisibleTextOffset || remotePosition.hasLiIndex ||
                            remotePosition.xpathAnchorId[0] != '\0' || remotePosition.hasParagraphIndex)) {
    Section tempSection(epub, remotePosition.spineIndex, renderer, cacheSuffix, landscapeLayout);
    bool refined = false;
    if (remotePosition.hasVisibleTextOffset) {
      const auto contentPage = tempSection.getPageForVisibleTextOffset(remotePosition.visibleTextOffset, true);
      if (contentPage.has_value()) {
        LOG_DBG("KOSync", "Visible offset %lu -> page %d (was %d)",
                static_cast<unsigned long>(remotePosition.visibleTextOffset), *contentPage, remotePosition.pageNumber);
        remotePosition.pageNumber = *contentPage;
        refined = true;
      } else {
        LOG_DBG("KOSync", "Visible offset %lu is beyond the cached section watermark",
                static_cast<unsigned long>(remotePosition.visibleTextOffset));
      }
    }
    if (!refined && remotePosition.hasLiIndex) {
      const auto liPage = tempSection.getPageForListItemIndex(remotePosition.liIndex);
      if (liPage.has_value()) {
        LOG_DBG("KOSync", "Li index %u -> page %d (was %d)", remotePosition.liIndex, *liPage,
                remotePosition.pageNumber);
        remotePosition.pageNumber = *liPage;
        refined = true;
      } else {
        LOG_DBG("KOSync", "Li index %u not found in section LUT", remotePosition.liIndex);
      }
    }
    if (!refined && remotePosition.xpathAnchorId[0] != '\0') {
      const auto anchorPage = tempSection.getPageForAnchor(std::string(remotePosition.xpathAnchorId));
      if (anchorPage.has_value()) {
        LOG_DBG("KOSync", "Anchor '%s' -> page %d (was %d)", remotePosition.xpathAnchorId, *anchorPage,
                remotePosition.pageNumber);
        remotePosition.pageNumber = *anchorPage;
        refined = true;
      } else {
        LOG_DBG("KOSync", "Anchor '%s' not found in section cache", remotePosition.xpathAnchorId);
      }
    }
    if (!refined && remotePosition.hasParagraphIndex) {
      const auto paragraphPage = tempSection.getPageForParagraphIndex(remotePosition.paragraphIndex);
      const auto nextParagraphPage = tempSection.getPageForParagraphIndex(remotePosition.paragraphIndex + 1);
      if (paragraphPage.has_value()) {
        int refinedPage = std::max(remotePosition.pageNumber, static_cast<int>(*paragraphPage));
        if (nextParagraphPage.has_value()) {
          const int lutSpan = static_cast<int>(*nextParagraphPage) - static_cast<int>(*paragraphPage);
          // Keep the percentage-derived page inside the paragraph's cached page range.
          // A one-page paragraph should not allow byte-percentage drift to jump to later paragraphs.
          if (lutSpan > 0 && refinedPage >= static_cast<int>(*nextParagraphPage)) {
            refinedPage = static_cast<int>(*nextParagraphPage) - 1;
          }
        }
        char nextParaBuf[8];
        if (nextParagraphPage.has_value())
          snprintf(nextParaBuf, sizeof(nextParaBuf), "%d", *nextParagraphPage);
        else
          snprintf(nextParaBuf, sizeof(nextParaBuf), "none");
        LOG_DBG("KOSync", "Paragraph %u -> LUT page %d, nextPara page %s, intra page %d, using %d",
                remotePosition.paragraphIndex, *paragraphPage, nextParaBuf, remotePosition.pageNumber, refinedPage);
        remotePosition.pageNumber = refinedPage;
      } else {
        LOG_DBG("KOSync", "Paragraph %u not found in section LUT", remotePosition.paragraphIndex);
      }
    }
  }
  return true;
}

void KOReaderSyncActivity::performUpload() {
  if (batchExitRequested()) {
    exitBatch();
    return;
  }
  if (savedPositionMissing) {
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = tr(STR_SYNC_LOCAL_POSITION_UNAVAILABLE);
    }
    requestUpdate(true);
    return;
  }
  // A user-chosen upload starts a new timed run; smart sync continues its own.
  if (timing.start == 0) timing.start = millis();
  {
    RenderLock lock(*this);
    state = UPLOADING;
    statusMessage = tr(STR_UPLOAD_PROGRESS);
  }
  // The render task draws this while the request runs.
  requestUpdate(true);

  // localProgress was pre-computed in EpubReaderActivity before the Epub was released.
  KOReaderProgress progress;

  // Optionally include document metadata (KOReader PR #15306)
  if (KOREADER_STORE.getSendMetadata()) {
    // Read title/author before the Epub is released below: smart sync still has
    // it loaded from progress mapping, and releasing it first (as this function
    // used to) cost a ~0.3 s reload before the PUT. From NO_REMOTE_PROGRESS the Epub is null, so this
    // loads it; guard the reads in case that fails. Filename is always safe.
    ensureEpubLoaded();
    KOReaderMetadata meta;
    const auto lastSlash = epubPath.rfind('/');
    meta.filename = (lastSlash != std::string::npos) ? epubPath.substr(lastSlash + 1) : epubPath;
    if (epub) {
      meta.title = epub->getTitle();
      meta.authors = epub->getAuthor();
      meta.loadExtended(*epub);
    } else {
      LOG_ERR("KOSync", "Epub unavailable for metadata; sending filename only");
    }
    progress.metadata = std::move(meta);
  }

  progress.document = documentHash;
  progress.progress = localProgress.xpath;
  progress.percentage = localProgress.percentage;
  progress.device = SETTINGS.getEffectiveDeviceName();

  // Rich CrossPoint position for the default CrossPoint sync server (lossless
  // CrossPoint<->CrossPoint sync). The HTTP client also enforces this boundary
  // before serializing the extension.
  if (KOREADER_STORE.supportsRichProgress()) {
    KOReaderRichPosition pos;
    const float pct = localProgress.percentage < 0.0f   ? 0.0f
                      : localProgress.percentage > 1.0f ? 1.0f
                                                        : localProgress.percentage;
    pos.pctQ = static_cast<uint32_t>(pct * 1000000.0f + 0.5f);
    pos.spineIndex = static_cast<uint16_t>(currentSpineIndex);
    pos.pageNumber = static_cast<uint16_t>(currentPage);
    pos.totalPages = static_cast<uint16_t>(totalPagesInSpine > 0 ? totalPagesInSpine : 1);
    pos.paragraphIndex = currentParagraphIndex;
    pos.xpath = localProgress.xpath;
    progress.position = std::move(pos);
  }

  // Release the Epub before the network call so the TLS handshake has enough free heap
  // (consistent with the release-before-sync pattern in performSync); nothing below needs it.
  epub.reset();

  netJob = NetJob{};
  netJob.kind = NetJobKind::Upload;
  netJob.progress = std::move(progress);
  startNetJob();
}

void KOReaderSyncActivity::finishUpload() {
  const NetJob& job = netJob;
  timing.put = job.elapsedMs;
  const auto result = job.result;

  logSyncTiming();

  if (result != KOReaderSyncClient::OK) {
    // Drop the radio while user reads the result; full teardown happens at silent reboot.
    if (!folderSync) wifiOff();
    {
      RenderLock lock(*this);
      state = SYNC_FAILED;
      progressFailed = true;
      statusMessage = KOReaderSyncClient::errorString(result);
    }
    requestUpdate();
    return;
  }

  RecentBookProgress::noteSynced(localCachePath, localBp, false);
  progressSucceeded = true;
  uploadExtras(AfterExtras::UploadComplete);
}

void KOReaderSyncActivity::onEnter() {
  Activity::onEnter();

  // Sync is a reader-originated activity, but its decision prompts are not
  // reader content. Keep their touch actions available even when the reader's
  // tap controls are disabled.
  if (mappedInput.hasTouchHardware()) {
    mappedInput.setReaderTouchscreenOverride(true);
    touchOverrideActive = true;
  }

  // The reader uses this activity as a tiny handoff so ActivityManager can run
  // reader onExit() before rebooting. Network boot uses the other constructor.
  if (restartBeforeNetwork) {
    const bool hasReaderOrientation = readerOrientation < CrossPointSettings::ORIENTATION_COUNT;
    if (hasReaderOrientation) ReaderUtils::applyOrientation(renderer, readerOrientation);
    // Zero means no reader override; valid orientations are encoded one-based.
    const uint32_t orientationPayload = hasReaderOrientation ? static_cast<uint32_t>(readerOrientation) + 1 : 0;
    silentRestartToNetwork(NetworkBootTarget::KOREADER_SYNC, orientationPayload);
    return;
  }

  LOG_INF("KOSync", "network entry free=%" PRIu32 " maxAlloc=%" PRIu32 " stack=%u", ESP.getFreeHeap(),
          ESP.getMaxAllocHeap(), static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  uint8_t syncOrientation =
      readerOrientation < CrossPointSettings::ORIENTATION_COUNT ? readerOrientation : SETTINGS.orientation;
  const PendingOverlayResume& resume = APP_STATE.pendingOverlayResume;
  if (!folderSync && resume.origin == PendingOverlayOrigin::Reader &&
      resume.overlay == PendingOverlayType::FrontlightDrawer && resume.preserveReaderOrientation &&
      resume.readerOrientation < CrossPointSettings::ORIENTATION_COUNT) {
    syncOrientation = resume.readerOrientation;
  }
  ReaderUtils::applyOrientation(renderer, syncOrientation);
  lockInitialConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);

  if (!localProgressDeferred && !localProgress.valid) {
    LOG_ERR("KOSync", "Cannot resolve local sync position (needs re-optimization=%d)",
            localProgress.needsReoptimization);
    state = SYNC_FAILED;
    progressFailed = true;
    statusMessage =
        localProgress.needsReoptimization ? tr(STR_SYNC_REOPTIMIZE_REQUIRED) : tr(STR_SYNC_LOCAL_POSITION_UNAVAILABLE);
    requestUpdate();
    return;
  }

  // Check for credentials first
  if (!KOREADER_STORE.hasCredentials()) {
    state = NO_CREDENTIALS;
    requestUpdate();
    return;
  }

  // Past this point every path uses WiFi.
  sdFontSystem.releaseLoadedFont(renderer);
  wifiActivated = true;
  timing.start = millis();

  // Check if already connected (e.g. from settings page auth)
  if (hasActiveStationWifiConnection()) {
    onWifiSelectionComplete(true);
    return;
  }

  // Launch WiFi selection subactivity
  LOG_INF("KOSync", "launch WiFi selection free=%" PRIu32 " maxAlloc=%" PRIu32 " stack=%u", ESP.getFreeHeap(),
          ESP.getMaxAllocHeap(), static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, true, true),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void KOReaderSyncActivity::onExit() {
  // Every way out (result, Skip book, Exit, failure) clears exactly what this
  // run settled, before the silent restart below. Progress counts as settled
  // when uploaded, applied from the server, or already in sync.
  uint8_t settled = progressSucceeded ? SyncPending::PROGRESS_BIT : 0;
  if (extrasAttempted && StatsUploadClient::settled(extrasResult.stats)) settled |= SyncPending::STATS_BIT;
  if (extrasAttempted && StatsUploadClient::settled(extrasResult.clippings)) settled |= SyncPending::CLIPPINGS_BIT;
  if (settled) SyncPending::clear(epubPath, settled);
  // Reconciled with the server: a remote position parked for this book is settled too.
  if (progressSucceeded && !documentHash.empty()) SyncParked::remove(documentHash);

  if (touchOverrideActive) {
    mappedInput.setReaderTouchscreenOverride(false);
    touchOverrideActive = false;
  }
  Activity::onExit();
  if (netTask.running()) {
    // Back mid-request: the reboot drops it at once. Other exits (sleep) wait
    // a little for it, then leave it running: deep sleep drops it.
    if (abandonNetJob) silentRestartToReader(true);
    netJobCancel = true;
    if (!netTask.join(NET_JOIN_TIMEOUT_MS)) {
      if (!folderSync) silentRestartToReader(true);  // returns only during deep sleep
      LOG_ERR("KOSync", "Net job still running at exit; left to deep sleep");
      return;  // its TLS session stays open
    }
  }
  KOReaderSyncClient::endSession();  // before the radio goes down

  // A bulk sync's owner keeps the connection for its next book.
  if (wifiActivated && !folderSync && !leaveNetworkInPlace()) silentRestartToReader(true);
}

void KOReaderSyncActivity::render(RenderLock&&) {
  // The bulk sync's progress screen stays up; touching the framebuffer here
  // would only cost a refresh.
  if (background) return;
  renderer.clearScreen();

  auto metrics = UITheme::getInstance().getMetrics();
  Rect screen = UITheme::getInstance().getScreenSafeArea(renderer, !mappedInput.hasTouchHardware(), false);

  const Rect header = TouchHeaderBackButton::headerRect(renderer, mappedInput, screen);
  const std::string heading = folderSync ? ReadingSyncUpload::displayName(epubPath) : tr(STR_KOREADER_SYNC);
  TouchHeaderBackButton::draw(renderer, header, heading.c_str(), true);
  // In a bulk sync Back leaves the whole sync, not this book.
  const char* backLabel = folderSync ? tr(STR_EXIT) : tr(STR_BACK);

  int top = screen.y + screen.height / 2 - 40;
  if (state == NO_CREDENTIALS) {
    UITheme::drawCenteredText(renderer, screen, UI_10_FONT_ID, top, tr(STR_NO_CREDENTIALS_MSG), true,
                              EpdFontFamily::BOLD);
    UITheme::drawCenteredText(renderer, screen, UI_10_FONT_ID, top + 40, tr(STR_KOREADER_SETUP_HINT), true,
                              EpdFontFamily::BOLD);

    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }

  if (state == SYNCING || state == UPLOADING) {
    UITheme::drawCenteredText(renderer, screen, UI_10_FONT_ID, top, statusMessage.c_str(), true, EpdFontFamily::BOLD);
    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(backLabel), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }

  if (state == SHOWING_RESULT) {
    const bool hasTouch = mappedInput.hasTouchHardware();
    top = TouchHeaderBackButton::contentTop(renderer, mappedInput, screen.y) + metrics.verticalSpacing;
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_PROGRESS_FOUND), true, EpdFontFamily::BOLD);
    top += renderer.getLineHeight(UI_10_FONT_ID) + metrics.verticalSpacing;

    // Remote chapter name requires Epub (loaded lazily in performSync before this state).
    const int remoteTocIndex = epub->getTocIndexForSpineIndex(remotePosition.spineIndex);
    const std::string remoteChapter =
        (remoteTocIndex >= 0)
            ? epub->getTocItem(remoteTocIndex).title
            : (std::string(tr(STR_SECTION_PREFIX)) + " " + std::to_string(remotePosition.spineIndex + 1));
    // Local chapter name was pre-computed before Epub was released.
    const std::string localChapter =
        !localChapterName.empty() ? localChapterName
                                  : (std::string(tr(STR_SECTION_PREFIX)) + " " + std::to_string(currentSpineIndex + 1));

    char remotePageStr[48];
    snprintf(remotePageStr, sizeof(remotePageStr), tr(STR_SYNC_PAGE_FORMAT), remotePosition.pageNumber + 1);
    char localPageStr[48];
    snprintf(localPageStr, sizeof(localPageStr), tr(STR_SYNC_PAGE_TOTAL_FORMAT), currentPage + 1, totalPagesInSpine);

    const long remoteTenths = ProgressSyncComparison::displayedTenths(remoteProgress.percentage);
    const long localTenths = ProgressSyncComparison::displayedTenths(localProgress.percentage);
    const ProgressSyncComparison::Card cards[] = {
        {tr(STR_SYNC_REMOTE_TITLE), remoteProgress.device.c_str(), remotePageStr, remoteChapter.c_str(),
         remoteProgress.percentage, remoteTenths > localTenths},
        {tr(STR_SYNC_LOCAL_TITLE), nullptr, localPageStr, localChapter.c_str(), localProgress.percentage,
         localTenths > remoteTenths},
    };

    ProgressSyncComparison::drawCards(renderer, screen, metrics, top, cards[0], cards[1]);

    const auto actions = ProgressSyncComparison::actionLayout(renderer, screen, metrics, hasTouch, folderSync ? 3 : 2);
    const char* actionLabels[] = {tr(STR_APPLY_REMOTE), tr(STR_UPLOAD_LOCAL), tr(STR_SKIP_BOOK)};
    TouchActionButtons::draw(renderer, actions, actionLabels, selectedOption, selectedOption, UI_10_FONT_ID);

    // Bottom button hints
    const auto labels =
        mappedInput.mapLabels(mappedInput.withBackArrow(backLabel), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }

  if (state == NO_REMOTE_PROGRESS) {
    UITheme::drawCenteredText(renderer, screen, UI_10_FONT_ID, top, tr(STR_NO_REMOTE_MSG), true, EpdFontFamily::BOLD);
    UITheme::drawCenteredText(renderer, screen, UI_10_FONT_ID, top + 40, tr(STR_UPLOAD_PROMPT));

    if (mappedInput.hasTouch()) {
      const auto actions = bottomActionLayout(screen, metrics, 2);
      const char* actionLabels[] = {tr(STR_UPLOAD), tr(STR_CANCEL)};
      TouchActionButtons::draw(renderer, actions, actionLabels, 0, -1, UI_10_FONT_ID);
    }

    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), tr(STR_UPLOAD), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }

  const Rect textArea{screen.x + metrics.contentSidePadding, screen.y, screen.width - metrics.contentSidePadding * 2,
                      screen.height};
  if (state == UPLOAD_COMPLETE || state == SYNC_COMPLETE) {
    top = screen.y + screen.height / 3;
    top += UITheme::drawCenteredWrappedText(renderer, textArea, UI_10_FONT_ID, top,
                                            state == UPLOAD_COMPLETE ? tr(STR_UPLOAD_SUCCESS) : tr(STR_ALREADY_SYNCED),
                                            2, true, EpdFontFamily::BOLD, 4) +
           24;
    // One line per kind once stats or clippings are on, as on the failure screen.
    if (extrasAttempted && (KOREADER_STORE.getSyncStats() || KOREADER_STORE.getSyncClippings()))
      drawExtrasResults(textArea, top, true);

    const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), tr(STR_DONE), "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }

  if (state == SYNC_FAILED) {
    top = screen.y + screen.height / 3;
    // Name what failed and for which book: a bulk sync shows one of these per book.
    const bool statsFailed = extrasAttempted && (StatsUploadClient::failed(extrasResult.stats) ||
                                                 StatsUploadClient::failed(globalStatsResult));
    const bool clippingsFailed = extrasAttempted && StatsUploadClient::failed(extrasResult.clippings);
    // A synced position is the headline even when stats or clippings failed.
    const char* resultHeading = progressSucceeded
                                    ? tr(STR_NEARBY_POSITION_SYNCED)
                                    : ReadingSyncUpload::failureHeading(progressFailed, statsFailed, clippingsFailed);
    top += UITheme::drawCenteredWrappedText(renderer, textArea, UI_10_FONT_ID, top, resultHeading, 2, true,
                                            EpdFontFamily::BOLD, 4) +
           8;
    const std::string book = bookTitle.empty() ? ReadingSyncUpload::displayName(epubPath) : bookTitle;
    top += UITheme::drawCenteredWrappedText(renderer, textArea, UI_10_FONT_ID, top, book.c_str(), 2, true,
                                            EpdFontFamily::REGULAR, 4) +
           16;
    // The reason, e.g. "Sync server returned HTTP 500"; the rows below carry extras failures.
    // A progress failure keeps its reason when stats and clippings were synced after it.
    const bool showReason = !statusMessage.empty() && (progressFailed || !extrasAttempted);
    if (showReason) {
      top += UITheme::drawCenteredWrappedText(renderer, textArea, UI_10_FONT_ID, top, statusMessage.c_str(), 3, true,
                                              EpdFontFamily::REGULAR, 4) +
             16;
    }
    top += 8;
    if (extrasAttempted) drawExtrasResults(textArea, top, !progressSucceeded && !showReason);
    if (folderSync && mappedInput.hasTouchHardware()) {
      const auto actions = bottomActionLayout(screen, metrics, 1);
      const char* actionLabels[] = {tr(STR_SKIP_BOOK)};
      TouchActionButtons::draw(renderer, actions, actionLabels, 0);
    }
    const auto labels =
        mappedInput.mapLabels(mappedInput.withBackArrow(backLabel), folderSync ? tr(STR_SKIP_BOOK) : "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4, true);
    renderer.displayBuffer(screenTransitionRefresh.modeFor(static_cast<uint8_t>(state)));
    return;
  }
}

void KOReaderSyncActivity::loop() {
  if (consumeInitialConfirmRelease()) {
    return;
  }

  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect screen = UITheme::getInstance().getScreenSafeArea(renderer, !mappedInput.hasTouchHardware(), false);
  const Rect header = TouchHeaderBackButton::headerRect(renderer, mappedInput, screen);
  if (TouchHeaderBackButton::wasTapped(mappedInput, header)) {
    returnToSource();
    return;
  }

  if (state == SYNCING || state == UPLOADING) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      returnToSource();
      if (!exitRequested) return;  // a bulk sync's running request ends first
    }
    pollNetJob();
    return;
  }

  if (folderSync && state == SYNC_FAILED) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      returnToSource();
      return;
    }
    // A failed progress fetch or coordinate map must not strand independent
    // saved stats/clippings; a pulled change's book leaves them to the push.
    if (!progressOnly && !extrasAttempted && !documentHash.empty()) {
      progressError = std::move(statusMessage);
      uploadExtras(AfterExtras::ShowFailure);
      return;
    }
    if (background) {
      finishFailed();
      return;
    }
    int x = 0, y = 0;
    const bool skipTapped =
        mappedInput.wasScreenTapped(x, y) && TouchActionButtons::indexAt(bottomActionLayout(screen, metrics, 1), x, y,
                                                                         TouchActionButtons::kDefaultGap / 2) == 0;
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || skipTapped) {
      LOG_INF("KOSync", "Skipping failed folder book: %s", epubPath.c_str());
      parkRemote();
      setResult(syncResult());
      finish();
    }
    return;
  }

  if (state == NO_CREDENTIALS || state == SYNC_FAILED || state == UPLOAD_COMPLETE || state == SYNC_COMPLETE) {
    if (autoReturnAt != 0 && millis() >= autoReturnAt) {
      returnToSource();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      returnToSource();
    }
    return;
  }

  if (state == SHOWING_RESULT) {
    const int optionCount = folderSync ? 3 : 2;
    auto chooseSelected = [this] {
      if (selectedOption == 0) {
        saveProgressAndReturn(remotePosition);
      } else if (selectedOption == 1) {
        performUpload();
      } else if (selectedOption == 2) {
        skipBook();
      }
    };

    {
      const auto actions =
          ProgressSyncComparison::actionLayout(renderer, screen, metrics, mappedInput.hasTouchHardware(), optionCount);
      if (actions.buttons[1].x != actions.buttons[0].x) {
        // The landscape two-row layout is not a single column, so hit-test the tap directly.
        int x = 0, y = 0;
        const int tapped = mappedInput.wasScreenTapped(x, y)
                               ? TouchActionButtons::indexAt(actions, x, y, TouchActionButtons::kDefaultGap / 2)
                               : -1;
        if (tapped >= 0) {
          selectedOption = tapped;
          chooseSelected();
          return;
        }
      } else {
        const Rect& first = actions.buttons[0];
        int touchedOption = -1;
        const auto touch = mappedInput.rowTouch(touchedOption, first.y, actions.buttons[1].y - first.y, actions.count,
                                                first.x, first.x + first.width, first.height);
        if (touch == MappedInputManager::RowTouch::Down) {
          if (selectedOption != touchedOption) {
            selectedOption = touchedOption;
            requestUpdate();
          }
          return;
        }
        if (touch == MappedInputManager::RowTouch::Tap) {
          selectedOption = touchedOption;
          chooseSelected();
          return;
        }
      }
    }

    // Navigate options
    if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
        mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      selectedOption = (selectedOption + optionCount - 1) % optionCount;
      requestUpdate();
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Down) ||
               mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      selectedOption = (selectedOption + 1) % optionCount;
      requestUpdate();
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      chooseSelected();
      return;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      returnToSource();
    }
    return;
  }

  if (state == NO_REMOTE_PROGRESS) {
    if (mappedInput.hasTouch()) {
      const auto& metrics = UITheme::getInstance().getMetrics();
      const Rect screen = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
      const auto actions = bottomActionLayout(screen, metrics, 2);
      int touchedOption = -1;
      const auto touch = mappedInput.rowTouch(
          touchedOption, actions.buttons[0].y, TouchActionButtons::kDefaultHeight + TouchActionButtons::kDefaultGap,
          actions.count, actions.buttons[0].x, actions.buttons[0].x + actions.buttons[0].width,
          actions.buttons[0].height);
      if (touch == MappedInputManager::RowTouch::Down) return;
      if (touch == MappedInputManager::RowTouch::Tap) {
        if (touchedOption == 0) {
          if (documentHash.empty()) {
            documentHash = calculateDocumentHashForMethod(epubPath, primaryMatchMethod);
          }
          performUpload();
        } else if (touchedOption == 1) {
          returnToSource();
        }
        return;
      }
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      // Calculate hash if not done yet
      if (documentHash.empty()) {
        documentHash = calculateDocumentHashForMethod(epubPath, primaryMatchMethod);
      }
      performUpload();
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      returnToSource();
    }
    return;
  }
}
