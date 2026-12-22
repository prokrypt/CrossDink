#pragma once
#include <Epub.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

#include "KOReaderCredentialStore.h"
#include "KOReaderSyncClient.h"
#include "ProgressMapper.h"
#include "activities/Activity.h"
#include "activities/ScreenTransitionRefresh.h"
#include "network/ReadingSyncUpload.h"

struct Rect;

/**
 * Activity for syncing reading progress with KOReader sync server.
 *
 * Flow:
 * 1. Connect to WiFi (if not connected)
 * 2. Calculate document hash
 * 3. Fetch remote progress
 * 4. Show comparison and options (Apply/Upload)
 * 5. Apply or upload progress
 */
class KOReaderSyncActivity final : public Activity {
 public:
  static constexpr const char* NAME = "KOReaderSync";

  explicit KOReaderSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const uint8_t readerOrientation)
      : Activity(NAME, renderer, mappedInput),
        currentSpineIndex(0),
        currentPage(0),
        totalPagesInSpine(1),
        primaryMatchMethod(DocumentMatchMethod::FILENAME),
        remoteMatchMethod(DocumentMatchMethod::FILENAME),
        remoteProgress{},
        remotePosition{},
        localProgress{},
        restartBeforeNetwork(true),
        readerOrientation(readerOrientation) {}

  explicit KOReaderSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string epubPath,
                                DocumentMatchMethod matchMethod, const uint8_t readerOrientation,
                                bool folderSync = false, bool includeGlobalStats = true)
      : Activity(NAME, renderer, mappedInput),
        epubPath(std::move(epubPath)),
        currentSpineIndex(0),
        currentPage(0),
        totalPagesInSpine(1),
        primaryMatchMethod(matchMethod),
        remoteMatchMethod(matchMethod),
        remoteProgress{},
        remotePosition{},
        localProgress{},
        localProgressDeferred(true),
        folderSync(folderSync),
        includeGlobalStats(includeGlobalStats),
        readerOrientation(readerOrientation) {}

  // Remote progress to a position in this book, as Apply does: rich position or
  // XPath, refined from the section cache (reads it; close the reader's section first).
  // False: no position map (re-optimize the EPUB). requireSavedCoordinate: this
  // book has no local position to scale a bare percentage by, so refuse one.
  static bool mapRemoteProgress(const std::shared_ptr<Epub>& epub, GfxRenderer& renderer,
                                const KOReaderProgress& remote, DocumentMatchMethod method, int currentSpine,
                                int totalPages, CrossPointPosition& remotePosition,
                                bool requireSavedCoordinate = false);
  static bool sameReadingProgress(float reader, float server);

  // Bulk sync behind its own progress screen: draw nothing and never wait for
  // input. An Ask on conflicts choice is kept (parked) for the end of the run,
  // and a failure is reported in the result instead of a Skip book screen.
  void setBackground() { background = true; }

  // Incremental bulk sync: apply a position the change feed already delivered
  // (no progress request), and leave stats and clippings to the push.
  void setRemoteProgress(KOReaderProgress remote) {
    injectedRemote = std::move(remote);
    progressOnly = true;
  }

  void onEnter() override;
  void onExit() override;
  bool usesWifi() const override { return true; }
  // HTTP client only: the Goodies remote keeps serving on its link.
  bool sharesWifiWithRemote() const override { return true; }
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == CONNECTING || state == SYNCING || state == UPLOADING; }
  // Result and prompt screens keep Wi-Fi up but idle: allow light sleep.
  bool allowsRadioIdleSleep() override { return !preventAutoSleep(); }
  bool isReaderActivity() const override { return true; }
  bool allowPowerAsConfirmInReaderMode() const override { return true; }

 private:
  enum State {
    WIFI_SELECTION,
    CONNECTING,
    SYNCING,
    SHOWING_RESULT,
    UPLOADING,
    UPLOAD_COMPLETE,
    SYNC_COMPLETE,
    NO_REMOTE_PROGRESS,
    SYNC_FAILED,
    NO_CREDENTIALS
  };

  std::shared_ptr<Epub> epub;  // null until lazy-loaded after TLS in performSync()
  std::string epubPath;
  std::string localChapterName;
  int currentSpineIndex;
  int currentPage;
  int totalPagesInSpine;
  std::optional<uint16_t> currentParagraphIndex;
  DocumentMatchMethod primaryMatchMethod;
  DocumentMatchMethod remoteMatchMethod;

  State state = WIFI_SELECTION;
  ScreenTransitionRefresh screenTransitionRefresh;
  std::string statusMessage;
  std::string documentHash;
  std::string primaryHash;

  // Remote progress data
  bool hasRemoteProgress = false;
  KOReaderProgress remoteProgress;
  CrossPointPosition remotePosition;

  // Loaded from saved reader progress after the remote TLS probe completes.
  KOReaderPosition localProgress;
  bool localProgressDeferred = false;
  bool savedPositionMissing = false;  // no readable progress record: never upload
  // The local position's cache folder and % there, for the KOSync badge.
  std::string localCachePath;
  uint16_t localBp = 0;
  bool restartBeforeNetwork = false;
  bool folderSync = false;
  bool includeGlobalStats = true;
  std::optional<KOReaderProgress> injectedRemote;
  bool progressOnly = false;
  bool syncSucceeded = false;
  bool progressSucceeded = false;
  bool progressFailed = false;  // the progress step failed (as opposed to stats or clippings)
  bool background = false;
  std::string bookTitle;  // from the EPUB once loaded; failure screens fall back to the file name
  bool extrasAttempted = false;
  bool exitingBatch = false;
  ReadingSyncUpload::ExtrasResult extrasResult;
  ReadingSyncUpload::GlobalStatsStep globalStatsFailedStep = ReadingSyncUpload::GlobalStatsStep::None;
  int globalStatsHttpCode = 0;
  StatsUploadClient::Result globalStatsResult = StatsUploadClient::Result::Skipped;
  ProgressSyncResult syncResult() const;
  // The reader can use a book-specific orientation that its teardown restores
  // before this activity gets control. Keep that one value through the
  // lightweight network reboot so every sync screen matches the book.
  uint8_t readerOrientation = CrossPointSettings::ORIENTATION_COUNT;

  // Selection in result screen (0=Apply, 1=Upload, 2=Skip book in a bulk sync).
  int selectedOption = 0;

  // Timed return for successful smart-sync terminal states.
  unsigned long autoReturnAt = 0;
  static constexpr unsigned long AUTO_RETURN_DELAY_MS = 1200;

  // Tracks whether this session activated WiFi. Set in onEnter past the credentials
  // check; checked in onExit to decide whether to silent-reboot. Can't rely on
  // WiFi.getMode() because performUpload() calls esp_wifi_stop() on the way out,
  // which makes WiFi.getMode() return WIFI_MODE_NULL.
  bool wifiActivated = false;
  bool lockInitialConfirmRelease = false;
  bool touchOverrideActive = false;

  // Phase timings (ms) of one network run, logged as one [SYNC] line when it ends.
  struct SyncTiming {
    unsigned long start = 0;
    uint32_t wifi = 0;
    uint32_t ntp = 0;
    uint32_t get = 0;
    uint32_t put = 0;
  };
  SyncTiming timing;
  void logSyncTiming();

  // Sync requests run on a worker task so a slow server never stalls the main
  // loop (8.5 s seen on a failed GET). The task works only on file-static job
  // state, so a request still running when sleep abandons it never touches `this`.
  bool netJobPending = false;  // main loop only: a started job not yet polled
  bool abandonNetJob = false;  // Back during a request: reboot drops it
  bool exitRequested = false;  // bulk sync: Back during a request, exit when it ends
  // What runs once stats and clippings are sent (they upload on the worker too).
  enum class AfterExtras : uint8_t { ReturnToSource, SyncComplete, UploadComplete, Skip, Defer, ShowFailure };
  AfterExtras afterExtras = AfterExtras::ReturnToSource;
  std::string progressError;  // ShowFailure: the progress step's message, kept while extras run
  static constexpr uint32_t NET_JOIN_TIMEOUT_MS = 3000;
  void startNetJob();
  void pollNetJob();
  void finishSync();
  void finishUpload();
  void finishExtras();
  void continueAfterExtras();

  void onWifiSelectionComplete(bool success);
  void performSync();
  void performUpload();
  // Sends stats and clippings (once), then continues with `next`; on failure shows SYNC_FAILED.
  void uploadExtras(AfterExtras next);
  // Per-data result rows; `withProgress` adds a Progress row (failure screen).
  void drawExtrasResults(Rect textArea, int y, bool withProgress = false) const;
  bool consumeInitialConfirmRelease();
  bool smartSyncEnabled() const;
  void markAutoReturn();
  void completeAlreadySynced();
  void ensureEpubLoaded();
  bool ensureLocalProgressLoaded();
  void saveProgressAndReturn(const CrossPointPosition& position);
  void returnToSource();
  // Bulk sync only: Skip book keeps the batch going, Exit stops all of it.
  void skipBook();
  // Background bulk sync: keep a conflict for the end of the run.
  void deferChoice();
  // Background bulk sync: report a failure and let the run continue.
  void finishFailed();
  void parkRemote();
  bool batchExitRequested() const { return folderSync && (exitingBatch || exitRequested); }
  void exitBatch();
};
