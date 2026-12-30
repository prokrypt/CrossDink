#pragma once
#include <Epub/RuledLineLayout.h>
#include <Txt.h>

#include <atomic>
#include <vector>

#include "BookLoadingFeedback.h"
#include "CrossPointSettings.h"
#include "PluginReaderEvents.h"
#include "ReaderButtonShortcuts.h"
#include "ReaderProgressSaveDebouncer.h"
#include "TxtPageIndex.h"
#include "activities/Activity.h"
#include "activities/boot_sleep/SleepCoverAssets.h"
#include "components/OptionPopup.h"
#if CROSSDINK_APP_CAP_TOUCH
#include "activities/reader/ReaderPinchGesture.h"
#endif

class TxtReaderActivity final : public Activity {
  PluginReaderEvents pluginEvents;
  OptionPopup quickActionsPopup;
  std::unique_ptr<Txt> txt;

  int currentPage = 0;
  int totalPages = 1;
  int pagesUntilFullRefresh = 0;
  // Session-only display toggle; cached page layout remains unchanged.
  bool statusBarVisible = true;
  ReaderButtonShortcuts readerButtonShortcuts;
  bool longPowerButtonHandled = false;
  bool longPressBackHandled = false;
  bool longPressMenuHandled = false;
  bool skipRecentBookUpdateOnEntry = false;
  bool smoothFullSwingPending = true;  // Noflash: full swing on open / after a covering screen
  ReaderProgressSaveDebouncer progressSaveDebouncer;
#if CROSSDINK_APP_CAP_TOUCH
  ReaderPinchGesture pinchFontGesture;
#endif

  // Streaming text reader - stores file offsets for each page
  TxtPageIndex pageIndex;
  struct PageLine {
    std::string text;
    RuledLineLayout row;
  };
  std::vector<PageLine> currentPageLines;
  int linesPerPage = 0;
  int viewportWidth = 0;
  bool initialized = false;
  // Pages past the shown one are measured one at a time while the loop is idle.
  std::unique_ptr<uint8_t[]> indexScratch;
  size_t nextPartialSavePages = 0;
  bool indexPaused = false;       // a read failed; the next page drawn at the end of the index resumes it
  bool indexSavePending = false;  // written by the idle loop, not by the draw that finished it
  bool staleIndexFile = false;    // index.bin is missing or of another layout
  bool resumeFailed = false;      // the saved position could not be read: it must not be overwritten
  bool pageReadFailed = false;

  // Set by the loop, read while drawing: 0 follows the global setting, 1 off, 2 on.
  std::atomic<uint8_t> autoFitOverride{0};
  std::atomic<uint16_t> fittedSpacingTenths{0};  // line spacing of the drawn page in 0.1%; 0 if not fitted
  char fittedSpacingLabel[16] = {};              // borrowed by the open popup

  // Cached settings for cache validation (different fonts/margins require re-indexing)
  int8_t cachedCharacterSpacing = 0;
  int cachedRuledViewport = -1;
  int cachedRowHeight = 0;
  int cachedFontId = 0;
  uint8_t cachedVerticalMargin = 0;
  uint8_t cachedHorizontalMargin = 0;
  uint8_t cachedParagraphAlignment = CrossPointSettings::LEFT_ALIGN;
  int cachedTopStatusBarHeight = 0;
  int cachedFooterReservedHeight = 0;
  ScreenInsets cachedViewableInsets;
  int cachedOrientedMarginTop = 0;
  int cachedOrientedMarginRight = 0;
  int cachedOrientedMarginBottom = 0;
  int cachedOrientedMarginLeft = 0;

  void renderPage();
  void renderStatusBar() const;

  void initializeReader();
  static size_t parseAndWrapLines(const uint8_t* buffer, size_t chunkSize, size_t fileOffset, size_t fileSize,
                                  int linesPerPage, const GfxRenderer& renderer, int fontId, int vw,
                                  std::vector<PageLine>* outLines, int8_t characterSpacing, int ruledViewportHeight,
                                  int requestedHeight, bool* fullPage = nullptr);
  static uint16_t fitPageLineSpacing(std::vector<PageLine>& lines, const GfxRenderer& renderer, int fontId,
                                     int viewportHeight, int8_t characterSpacing);
  void showAutoFitLineSpacingOptions();
  bool loadPageAtOffset(size_t offset, std::vector<PageLine>* outLines, size_t& nextOffset, uint8_t* scratch = nullptr);
  void addPageBoundary(size_t next);
  // Measures pages until throughOffset is covered, at most maxPages. RenderLock held.
  void extendIndex(size_t throughOffset, size_t maxPages);
  // Not while the cover worker runs: back-to-back index passes leave it one tick in each.
  bool hasIndexWork() const {
    return initialized && !sleepCovers.busy() &&
           (staleIndexFile || indexSavePending || (!pageIndex.complete && !indexPaused));
  }
  void indexWhenIdle();
  void turnPage(bool forward);
  void discardLayout();
  void updateRecentBookEntry();
  bool loadPageIndexCache(const char* name);
  void savePageIndexCache() const;
  uint32_t pageFileOffset(int page) const;
  bool saveProgress(int page, bool hold = false);
  bool queueProgressSave();
  bool flushQueuedProgress(bool hold = false);
  void saveProgressBeforeRestart();
  void loadProgress();
  void toggleDarkMode();
  void toggleHomeButtonInReader();
  bool consumeLongPowerButtonRelease();
  bool consumeLongPowerButtonHold();
  static bool supportsQuickAction(CrossPointSettings::SHORT_PWRBTN action);
  bool executeReaderShortcutAction(CrossPointSettings::SHORT_PWRBTN action);
  bool executePowerButtonAction();
  bool executeLongPressBackAction();
  bool changeReaderFontSize(bool larger, FontSizeStepMode mode = FontSizeStepMode::Wrap);
  void cycleReaderFont();
  void rebuildTextLayout();
  void openReaderMenu();
  bool applyReaderOrientation(uint8_t orientation);
#if CROSSDINK_APP_CAP_TOUCH
  bool handlePinchFontResize();
  void resetPinchFontGesture();
#endif

  BookLoadingFeedback openingFeedback;
  bool firstPageShown = false;  // Ghost Busters run on the first one after opening
  bool recentsPending = true;   // recent books wait for the first page
  uint32_t pageShownAtMs = 0;
  SleepCoverAssets::BackgroundPreparation sleepCovers;
  bool showOpeningFeedback() {
    if (!openingFeedback.showIfDue(renderer)) return false;
    pagesUntilFullRefresh = 0;
    return true;
  }

 public:
  explicit TxtReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::unique_ptr<Txt> txt,
                             int initialRefreshCountdown, bool skipRecentBookUpdateOnEntry = false,
                             BookLoadingFeedback openingFeedback = {})
      : Activity("TxtReader", renderer, mappedInput),
        txt(std::move(txt)),
        pagesUntilFullRefresh(initialRefreshCountdown),
        skipRecentBookUpdateOnEntry(skipRecentBookUpdateOnEntry),
        openingFeedback(openingFeedback) {}
  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override {
    sleepCovers.finish();
    if (!flushQueuedProgress()) LOG_ERR("PEVT", "Reader progress save failed before sleep");
    pluginEvents.poll(getCurrentBookPath());
    pluginEvents.flush(getCurrentBookPath());
  }
  // Noflash swings fully on open and after a covering screen (see EpubReaderActivity).
  void onCovered() override {
    smoothFullSwingPending = true;
    renderer.setSmoothGray(SETTINGS.textAntiAliasing == CrossPointSettings::TEXT_AA_SMOOTH);  // see EpubReaderActivity
  }
  void loop() override;
  bool skipLoopDelay() override {
    return readerButtonShortcuts.pending() || (firstPageShown && hasIndexWork() && !quickActionsPopup.isActive());
  }
  void render(RenderLock&&) override;
  bool handleTwoFingerSwipeAction(CrossPointSettings::TWO_FINGER_SWIPE_ACTION action) override;
  bool handleTwoFingerRotation(bool clockwise) override;
  bool prepareManualRefresh() override {
    pagesUntilFullRefresh = -1;
    return true;
  }
  bool isReaderActivity() const override { return true; }
  bool isBookReaderActivity() const override { return true; }
  bool usesMenuButtonOrientation() const override { return quickActionsPopup.isActive(); }
  // cppcheck-suppress uselessOverride ; differs from the base only on some device builds
  bool usesFullScreenReaderVerticalSwipes() const override {
#if defined(FREEINK_DEVICE_STICKY) && FREEINK_DEVICE_STICKY
    return true;
#else
    return false;
#endif
  }
  bool canSnapshotForSleepOverlay() const override { return true; }
  bool allowPowerAsConfirmInReaderMode() const override { return quickActionsPopup.isActive(); }
  bool blocksGlobalInput() const override { return quickActionsPopup.isActive(); }
  bool handleShortcutAction(uint8_t action) override;
  bool handleShortcutAction(CrossPointSettings::SHORT_PWRBTN action) override;
  std::string getCurrentBookPath() const override { return txt ? txt->getPath() : std::string{}; }
  std::string getCurrentBookTitle() const override { return txt ? txt->getTitle() : std::string{}; }
  bool getFrontlightPanelBookDetails(FrontlightPanelBookDetails& details) override;
  // The panel leads to Settings, whose update and font downloads restart the device.
  void onFrontlightPanelOpened() override { saveProgressBeforeRestart(); }
  bool flushHeldProgress() override;
  bool handleFrontlightPanelResult(const FrontlightPanelResult& result) override;

  // Renders the last saved page to the frame buffer without flushing to display.
  // Used by SleepActivity to prepare the background for the overlay sleep mode.
  // Returns false if the page cannot be loaded (missing cache / file error).
  static bool drawCurrentPageToBuffer(const std::string& filePath, GfxRenderer& renderer);
  ScreenshotInfo getScreenshotInfo() const override;
};
