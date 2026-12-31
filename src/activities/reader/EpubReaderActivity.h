#pragma once
#include <Epub.h>
#include <Epub/FootnoteEntry.h>
#include <Epub/Page.h>
#include <Epub/Section.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <Knobs.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <optional>
#include <string>

#include "BookLoadingFeedback.h"
#include "BookPageEstimate.h"
#include "BookReadingSpeed.h"
#include "BookReadingStats.h"
#include "BookSearchSelection.h"
#include "BookmarkStore.h"
#include "DailyReadingStats.h"
#include "EndOfBookOptions.h"
#include "EpubLinkReturnState.h"
#include "EpubReaderMenuModel.h"
#include "FootnoteLinkTargets.h"
#include "GlobalReadingStats.h"
#include "ManualPageTurnQueue.h"
#include "PluginReaderEvents.h"
#include "ReaderButtonShortcuts.h"
#include "ReaderProgressSaveDebouncer.h"
#include "ReaderRuling.h"
#include "ReadingSessionJournal.h"
#include "ReadingSessionStats.h"
#include "SectionCacheRepairState.h"
#include "StableReadingPace.h"
#include "activities/Activity.h"
#include "activities/reader/TouchReaderPreviewModel.h"
#include "components/HomeCoverThumbs.h"
#include "components/OptionPopup.h"
#include "components/Toast.h"
#include "sync/KeptPosition.h"
#include "util/ReaderBookProgress.h"
#include "util/ReaderStatusBarConfig.h"
#if CROSSDINK_APP_CAP_TOUCH
#include "activities/reader/ReaderPinchGesture.h"
#endif

namespace ReaderUtils {
struct TouchPageTurn;
}

class EpubReaderActivity final : public Activity {
  PluginReaderEvents pluginEvents;
#ifdef SIMULATOR
  friend struct EpubReaderCompletionSmokeTest;
#endif
 public:
  // The End of book menu is a plain list: Home button / bottom-edge swipe go Home as elsewhere.
  bool usesFullScreenReaderVerticalSwipes() const override {
    return !(endOfBookOptions && endOfBookOptions->menuActive());
  }
  bool allowFrontlightPanelGesture() const override { return !isContentsPreview(); }

  struct ReaderSettingsSnapshot {
    uint8_t fontFamily = 0;
    uint8_t readerFontPointSize = 14;
    uint8_t lineHeightPercent = 100;
    uint8_t wordSpacing = 0;
    uint8_t characterSpacing = 5;
    uint8_t orientation = 0;
    uint8_t screenMarginVertical = 5;
    uint8_t screenMarginHorizontal = 5;
    uint8_t publisherPageNumbers = 0;
    uint8_t paragraphAlignment = 0;
    uint8_t embeddedStyle = 1;
    uint8_t publisherFonts = 0;
    uint8_t hyphenationEnabled = 0;
    uint8_t textAntiAliasing = 1;
    uint8_t textDarkness = 0;
    uint8_t ruledLines = 0;
    uint8_t epubAutoFitLineSpacing = 0;
    uint8_t imageRendering = 0;
    uint8_t extraParagraphSpacing = 1;
    uint8_t paragraphIndentation = 0;
    uint8_t focusReadingEnabled = 0;
    uint8_t guideReadingEnabled = 0;
    uint8_t epubRenderMode = 0;
    char sdFontFamilyName[64] = "";
  };

  struct BookReaderSettingsData {
    bool hasAutoPageTurnInterval = false;
    uint16_t autoPageTurnSeconds = 0;
    bool hasCustomReaderSettings = false;
    uint32_t readerSettingsOverrideMask = 0;
    bool hasSafeModeOverride = false;
    bool hasRenderModeOverride = false;
    bool hasDictionaryFontOverride = false;
    uint8_t renderMode = 0;
    // Fixed-size per-book state lives inside the already heap-owned reader
    // activity. It avoids a separate string allocation during dictionary use.
    char dictionarySdFontFamilyName[64] = "";
    // Zero follows the reader's current physical point size.
    uint8_t dictionaryFontPointSize = 0;
    uint8_t wordHoldAction = CrossPointSettings::WORD_HOLD_USE_GLOBAL;
    ReaderSettingsSnapshot readerSettings;
  };

 private:
  // The on-disk settings record also carries the dictionary family. Keeping it
  // out of the long-lived reader object matters on the C3: this activity is
  // allocated immediately before an EPUB section needs its largest block.
  // Dictionary children load and own the fixed name only while they are open.
  struct ActiveBookReaderSettingsData {
    bool hasAutoPageTurnInterval = false;
    uint16_t autoPageTurnSeconds = 0;
    bool hasCustomReaderSettings = false;
    uint32_t readerSettingsOverrideMask = 0;
    bool hasSafeModeOverride = false;
    bool hasRenderModeOverride = false;
    uint8_t renderMode = 0;
    ReaderSettingsSnapshot readerSettings;

    ActiveBookReaderSettingsData() = default;
    explicit ActiveBookReaderSettingsData(const BookReaderSettingsData& source)
        : hasAutoPageTurnInterval(source.hasAutoPageTurnInterval),
          autoPageTurnSeconds(source.autoPageTurnSeconds),
          hasCustomReaderSettings(source.hasCustomReaderSettings),
          readerSettingsOverrideMask(source.readerSettingsOverrideMask),
          hasSafeModeOverride(source.hasSafeModeOverride),
          hasRenderModeOverride(source.hasRenderModeOverride),
          renderMode(source.renderMode),
          readerSettings(source.readerSettings) {}
  };

  std::shared_ptr<Epub> epub;
  ActiveBookReaderSettingsData initialBookReaderSettings;
  std::unique_ptr<Section> section = nullptr;
  // Next chapter, built on buildWorker while the last pages of this one are read, or
  // another part of a chapter split over several files.
  // Dropping it mid-build suspends to a partial cache that resumes when the chapter opens.
  std::unique_ptr<Section> nextSection = nullptr;
  bool exitingForSleep = false;
  ReaderRenderSpec nextSectionSpec;
  const char* nextSectionSuffix = "";
  int nextSectionSpine = -1;       // the spine item in nextSection
  bool nextSectionParked = false;  // another chapter opened meanwhile: only kept until its pages are saved
  int nextSpineTried = -1;         // one try per spine, so a cached or failed chapter is not retried
  int siblingsTried = 0;           // parts of this split chapter handed to nextSection since the section loaded
  int currentSpineIndex = 0;
  // Chapters checked for being a contents document (-1 = free slot), oldest replaced first.
  struct NavigationDocumentProbe {
    int spineIndex = -1;
    bool isContents = false;
  };
  std::array<NavigationDocumentProbe, 4> navigationDocumentProbes{};
  uint8_t nextNavigationDocumentProbe = 0;
  int nextPageNumber = 0;
  int activeSectionFontId = 0;
  std::optional<uint16_t> pendingPageJump;
  // Set when navigating to a footnote href with a fragment (e.g. #note1).
  // Cleared on the next render after the new section loads and resolves it to a page.
  std::string pendingAnchor;
  std::string pendingFootnotePreviewAnchor;
  bool activeFootnotePreview = false;
  // Chapter shown as a contents page, or -1. Tied to the chapter, so leaving it any way ends the preview.
  std::atomic<int> contentsPreviewSpine{-1};
  bool isContentsPreview() const { return contentsPreviewSpine.load(std::memory_order_relaxed) == currentSpineIndex; }

  // Search in this book: while a match is shown (searchPreview) the saved progress, stats and time left stay at
  // the page the search was opened from, until Stay Here or anything else that moves on from the match.
  std::atomic<bool> searchPreview{false};  // written under RenderLock
  BookSearchSelection bookSearchSelection;
  std::string searchHighlightQuery;
  bool pendingSearchHighlightResolve = false;  // the next render finds the match's words
  int searchHitPage = 0;
  uint16_t searchStartWord = 0;  // the match on searchHitPage, in visible words; none while the count is 0
  uint8_t searchWordCount = 0;
  int searchOriginSpine = 0;
  uint16_t searchOriginPage = 0;
  int searchOriginPercent = 0;
  enum class SearchInput : uint8_t { None, List, Stay, Previous, Next };
  SearchInput searchInput = SearchInput::None;  // main loop only; waits for the render lock
  void openBookSearch(bool returnToReaderMenu);
  void openSearchResultsList();
  void captureSearchOrigin();
  void jumpToSearchHit();
  void keepSearchHit();
  void endSearchPreview();
  bool handleSearchPreviewInput(const ReaderUtils::TouchPageTurn& touch, bool confirmReleased);
  void resolveSearchHighlight();
  void drawSearchHighlight(const Page& page, int fontId, int orientedMarginTop, int orientedMarginLeft) const;
  std::optional<ReaderStatusBarPosition> searchHintBar() const;
  void drawSearchHints() const;
  // The shown page is a look elsewhere, not the reading position.
  bool positionIsPreview() const { return activeFootnotePreview || searchPreview; }

  int pagesUntilFullRefresh = 0;
  // A Sync Progress return can leave non-reader UI on the panel. This is a
  // one-shot clean base for its first image page; normal image-page cleanup
  // uses pagesUntilFullRefresh independently.
  bool cleanImageBasePending = false;
  // Noflash holds B/W over the Fast base. Book open and the first page after a
  // covering screen (drawer, menus) swing fully so nothing of it ghosts.
  bool smoothFullSwingPending = true;
  // The image page whose grayscale pass last reached the panel. Redrawing that
  // same page (an overlay closed) needs no gray-residue cleanup.
  struct GrayImageOnPanel {
    int spine = -1;
    int page = -1;
    int16_t x = 0, y = 0, w = 0, h = 0;
    bool operator==(const GrayImageOnPanel& o) const {
      return spine == o.spine && page == o.page && x == o.x && y == o.y && w == o.w && h == o.h;
    }
  };
  GrayImageOnPanel grayImageOnPanel;
  bool skipRecentBookUpdateOnEntry = false;
  // onEnter() bookkeeping the first page doesn't need, run by the first loop().
  struct OpenTail {
    bool pending = false;
    int spineIndex = 0;
    int pageNumber = 0;
    int pageCount = 0;
    std::optional<uint32_t> textOffset;
  } openTail;
  void finishOpenTail();
  bool removeRecentBookEntry();
  int cachedSpineIndex = 0;
  int cachedChapterPageNumber = 0;
  int cachedTocIndex = -1;  // resolved against the old layout before a settings-driven reset
  int cachedChapterTotalPageCount = 0;
  std::optional<uint32_t> cachedVisibleTextOffset;
  struct ChapterGroupEstimateCache {
    int currentSpineIndex = -1;
    int firstSpineIndex = -1;
    int lastSpineIndex = -1;
    uint32_t settingsSignature = 0;
    uint64_t knownSiblingImageUnits = 0;
    uint64_t knownSiblingNonImageUnits = 0;
    uint32_t knownSiblingBytes = 0;
    uint32_t unknownSiblingBytes = 0;
    uint64_t precedingKnownImageUnits = 0;
    uint64_t precedingKnownNonImageUnits = 0;
    uint32_t precedingUnknownBytes = 0;
    uint16_t unknownSiblingCount = 0;
    uint16_t precedingUnknownCount = 0;
    // One bit per part from firstSpineIndex on, the first MAX_TRACKED_PARTS only: counted in the unknown
    // sums above, or counted as far as a partial cache goes.
    uint64_t unknownParts = 0;
    uint64_t partialParts = 0;
    bool siblingEstimateUsed = false;
    bool valid = false;
    static constexpr int MAX_TRACKED_PARTS = 64;
    uint64_t partBit(const int spineIndex) const {
      const int part = spineIndex - firstSpineIndex;
      return part >= 0 && part < MAX_TRACKED_PARTS ? uint64_t{1} << part : 0;
    }
    void addKnown(int spineIndex, uint32_t bytes, const Section& part);
    // A part now has its whole layout; does nothing unless it was counted as unknown.
    void noteBuilt(int spineIndex, uint32_t bytes, const Section& part);
  } chapterGroupEstimate;
  bool pendingRelayoutReposition = false;
  // The resume target came from this device's own save (page + text offset).
  bool pendingSavedPositionResume = false;
  uint16_t cachedPageParagraphIndex = UINT16_MAX;
  uint16_t cachedPageParagraphOffset = 0;
  uint16_t cachedPageParagraphSpan = 0;
  std::atomic<uint8_t> pendingHeapShapeReaderRedrawStages{0};
  static constexpr uint8_t HEAP_SHAPE_REDRAW_CLIP = 1U << 0;
  static constexpr uint8_t HEAP_SHAPE_REDRAW_DICT = 1U << 1;
  unsigned long lastPageTurnTime = 0UL;
  unsigned long pageTurnDuration = 0UL;
  ManualPageTurnQueue pendingManualPageTurns;
  QueuedTurnRenderingState queuedTurnRendering;
  // Any event that makes the current AA pass moot (menu, rotation, sleep, ...)
  // bumps this from the input loop; the render task compares it with the value
  // it saw when its render began. Unlike the turn queue, clearing queued turns
  // can't erase it.
  std::atomic<uint32_t> aaCancelEpoch{0};
  std::atomic<const char*> aaCancelReason{"event"};
  uint32_t aaRenderEpoch = 0;   // render task only
  bool aaCancelLogged = false;  // render task only
  // Set by the render task when it cancels an AA pass, cleared when a render
  // starts; the input loop redraws the page once it is foreground and idle.
  std::atomic<bool> aaRedrawPending{false};
  unsigned long pageShownAtMs = 0UL;
  unsigned long lastRenderCompleteMs = 0UL;
  int idlePrewarmSpine = -1;
  int idlePrewarmPage = -1;
  int idlePrewarmFontId = 0;
  // Next page drawn ahead while idle, into PSRAM (S3). Used by at most the next
  // page-turn render; every renderContents() call clears it.
  HeapByteBuffer prerenderFrameBuffer;
  HeapByteBuffer prerenderSavedFrame;
  std::unique_ptr<Page> prerenderedPage;
  const Section* prerenderedSection = nullptr;
  uint32_t prerenderedKey = 0;
  int prerenderedSpine = -1;
  int prerenderedPageIndex = -1;
  bool prerenderedReady = false;
  const Section* prerenderAttemptSection = nullptr;
  int prerenderAttemptSpine = -1;
  int prerenderAttemptPage = -1;
  bool paceSampleWarmupPending = true;
  uint32_t sessionStartPaceMillis = 0;
  uint16_t sessionStartPaceSampleCount = 0;
  uint32_t sessionPaceSampleSeconds = 0;
  uint16_t sessionPaceSampleCount = 0;
  BookPageEstimate bookPageEstimate;
  StableReadingPace stableReadingPace;
  BookReadingSpeed sessionReadingSpeed;  // since this opening of the book; the book's totals are in stats
  ReadingSpeedPageWords readingSpeedPageWords;
  bool readingSpeedContinuation = false;
  bool readingSpeedWarmupPending = true;
  // A display fallback while fresh text pace or chapter density is unavailable.
  mutable uint32_t lastBookTimeLeftSeconds = 0;
  mutable uint32_t lastChapterTimeLeftSeconds = 0;
  mutable int lastChapterTimeLeftSpine = -1;
  double stableTextPosition = 0;
  double stableTextTotal = 0;
  double pendingStableReadStart = 0;
  uint32_t pendingStableReadSeconds = 0;
  int pendingStableReadSpine = -1;
  int pendingStableReadPage = -1;
  bool hasStableTextPosition = false;
  int stableTextSpine = -1;
  int stableTextPage = -1;
  void refreshStableTextProgress();
  uint32_t sessionReadingSeconds = 0;
  DailyReadingStats::Session dailyReadingSession;
  void startDailyReadingInterval();
  uint16_t lastAutoPageTurnIntervalSeconds = 0;
  bool bookHasCustomReaderSettings = false;
  bool bookHasAutoPageTurnInterval = false;
  bool bookHasRenderModeOverride = false;
  bool restoreGlobalReaderSettingsOnExit = false;
  ReaderSettingsSnapshot globalReaderSettingsBeforeBook;
  bool bookReaderSettingsSuspendedForGlobalEdit = false;
  ReaderSettingsSnapshot suspendedBookReaderSettings;
  BookReadingStats stats;
  LazyGlobalReadingStats globalStats;  // read once the first page is shown, or on first use
  bool bookStatsEnabled = true;
  bool statsTrackingActive = true;
  bool paceDirty = false;
  bool pendingStatsCommit = false;
  ReadingSessionDates readingSessionDates;
  ReadingSessionJournal::Session readingSessionJournal;
  int16_t renderedProgressPermille = ReadingSessionJournal::UNKNOWN_PROGRESS;  // last shown page, for sessions
  void syncStatsTrackingState();
  void commitReadingStatsSession();
  uint32_t globalStatsResetRevisionAtPanelOpen = 0;
  uint32_t ttfRenderGenerationAtPanelOpen = 0;
  bool pendingTtfRenderRelayout = false;
  // Set by onEnter: the first render loads the SD font, keeping its SD reads off the main loop.
  bool readerFontLoadPending = false;
  void relayoutAfterTtfRenderChange();
  // Signals that the next render should reposition within the newly loaded section
  // based on a cross-book percentage jump.
  bool pendingPercentJump = false;
  // Normalized 0.0-1.0 progress within the target spine item, computed from book percentage.
  float pendingSpineProgress = 0.0f;
  std::optional<uint32_t> pendingReferenceUnitOffset;
  uint32_t pendingReferenceUnitCount = 0;
  bool pendingReferenceUnitsAreCharacters = false;
  std::optional<uint16_t> pendingResolvedReferencePage;
  uint16_t pendingParagraphIndex = UINT16_MAX;
  ReaderDrawerState touchReaderDrawerState{};
#if CROSSDINK_APP_CAP_TOUCH
  std::unique_ptr<TouchReaderPreviewModel> touchReaderPreviewModel;
  bool touchReaderPreviewAllocationAttempted = false;
#endif
  uint16_t pendingClippingIndex = UINT16_MAX;
  bool pendingScreenshot = false;
  bool pendingSyncSaveError = false;
  bool automaticPageTurnActive = false;
  // Session-only display toggle. Layout continues to reserve the same status
  // lane, so switching it never changes the EPUB's page breaks.
  bool statusBarVisible = true;
  bool longPressMenuHandled = false;
  bool longPressBackHandled = false;
  bool longPowerButtonHandled = false;
  OptionPopup quickActionsPopup;
  ReaderButtonShortcuts readerButtonShortcuts;
  bool touchDictionaryLookupHandled = false;
  int pageLoadRetryCount = 0;
  SectionCacheRepairState sectionCacheRepair;
  enum class BookmarkFeedbackType : uint8_t {
    Added,
    Removed,
    LimitReached,
  };
  bool pendingBookmarkFeedback = false;
  bool pendingBookmarkSave = false;  // written by the next loop(), under the feedback's ink
  BookmarkFeedbackType bookmarkFeedbackType = BookmarkFeedbackType::Added;
  unsigned long bookmarkFeedbackShowTime = 0UL;
  bool pendingCompletedFeedback = false;
  bool completedFeedbackIsFinished = false;
  unsigned long completedFeedbackShowTime = 0UL;
  bool pendingTiltPageTurnFeedback = false;
  bool tiltPageTurnFeedbackEnabled = false;
  bool homeButtonInReaderFeedback = false;
  unsigned long tiltPageTurnFeedbackShowTime = 0UL;
  bool pendingRenderModeToast = false;
  bool renderModeToastShown = false;
  bool pendingSafeModeToast = false;
  bool safeModeToastShown = false;
  uint8_t renderModeToastMode = 0;
  unsigned long renderModeToastShowTime = 0UL;
  std::unique_ptr<uint8_t[]> renderModeToastRegionBuffer;
  size_t renderModeToastRegionBufferSize = 0;
  Rect renderModeToastRegion;
  bool renderModeToastRegionSaved = false;
  int completionTriggerSpineIndex = -1;
  float completionTriggerSpineProgress = 1.0f;
  bool completionPromptQueued = false;
  bool completionPromptShown = false;
  bool completionTriggerSeenBelow = false;
  bool completionTriggerCrossed = false;
  bool lastAtOrPastCompletionTrigger = false;

  // Tracks whether this book is currently removed from Recent Books by the
  // removeReadBooksFromRecents feature (set at End-of-Book, cleared if paged back in).
  bool recentsEntryRemoved = false;
  // Set when the reader is left at end-of-book and SETTINGS.moveFinishedToReadFolder is on.
  // Consumed in onExit() to relocate the finished book into /Read/.
  bool pendingReadFolderMove = false;
  // The end screen owns these UI resources only while it is visible.
  std::unique_ptr<EndOfBookOptions> endOfBookOptions;
  std::atomic<bool> endOfBookMenuActive{false};
  // First menu press made while the end-of-book menu was still loading (main loop only).
  EndOfBookOptions::MenuKey queuedEndOfBookKey = EndOfBookOptions::MenuKey::None;
  bool endOfBookHomeUnlocked = false;  // Home key lock lifted while the menu is open

  // Footnote support
  std::vector<FootnoteEntry> currentPageFootnotes;
  // Page links that lead to a chapter or the contents page, a bit per currentPageFootnotes entry.
  // Checked one link per idle pass, so the reader menu opens without reading the SD card for it.
  uint16_t navigationLinks = 0;
  uint8_t checkedLinks = 0;
  // The links the Footnotes menu leaves to a tap. Without touch the menu is the only way to follow them.
  uint16_t tapOnlyLinks() const { return mappedInput.hasTouch() ? navigationLinks : 0; }
  // The last link file looked up: the links of a page mostly lead to the same one.
  struct {
    std::string path;
    int sourceSpine = -1;
    int spine = -1;
  } resolvedLink;
  uint16_t currentPageFittedSpacing = 0;  // Page::fittedLineSpacingTenths, for the drawer
  // Pictures of the page on screen that the viewer can open (guarded by RenderLock).
  struct ImageTarget {
    int x, y;
    ImageBlock image;
  };
  std::vector<ImageTarget> imageTargets;
#if CROSSDINK_APP_CAP_TOUCH
  ReaderPinchGesture pinchFontGesture;
  FootnoteLinkTargets currentPageFootnoteTouchTargets{};
#endif
  using SavedPosition = EpubLinkReturnState::Position;
  static constexpr int MAX_FOOTNOTE_DEPTH = EpubLinkReturnState::MAX_DEPTH;
  SavedPosition savedPositions[MAX_FOOTNOTE_DEPTH] = {};
  // Render can pop a failed preview. Only the depth is read without RenderLock.
  std::atomic<int> footnoteDepth{0};
  // Main-loop input only; the saved depth prevents a second pop after render recovery.
  int deferredFootnoteBackDepth = 0;

  // Viewport of the last render(), captured so loop()'s lazy partial-extension start
  // builds with identical layout parameters to the pages already rendered.
  uint16_t buildViewportWidth = 0;
  uint16_t buildViewportHeight = 0;
  // Set when the lazy extension start failed, so loop() does not retry every tick.
  bool partialRebuildStartFailed = false;
  // Set when a background extension build aborted for low heap. startBuild() still succeeds in
  // that state -- it is the layout inside buildSomeMore() that runs out of memory -- so without
  // this flag loop() would restart the same doomed build every tick, and skipLoopDelay() would
  // hold the loop at full speed while it did. The reader keeps the pages already laid out; a
  // build is only re-attempted from render() if the reader actually pages past the watermark.
  bool partialRebuildAbortedForLowMemory = false;
  // One-shot guard for the silent restart used before EPUB layout fallback modes. The restart token
  // restores this guard after boot so the resumed attempt can fall through to those modes.
  bool lowMemoryPartialRestartAttempted = false;
  bool backgroundBuildPausedForLowMemory = false;
  // Input should win the next RenderLock race. Keep the incremental parser alive,
  // but do not start another background chunk until the requested render begins.
  std::atomic<bool> backgroundBuildYieldForInput{false};
  // A loan destroys page pixels. The loop normally recomposes under RenderLock;
  // failed storage recovery leaves this set until render() supplies a safe base.
  std::atomic<bool> pageBufferStale{false};
  void invalidatePageBufferAfterBuild(uint32_t loansBefore);
  bool backgroundBuildCanUsePageBuffer() const;
  bool renderQuickActionsPopup();
  void restoreStalePageBufferForInputLock();
  bool restoreCurrentPageBufferAfterSilentIndex();
  std::atomic<bool> sectionBuildCancelRequested{false};
  std::atomic<bool> goHomeAfterBuildCancel{false};

  // Last position successfully persisted by saveProgress, used to skip redundant
  // writeAtomic calls on no-op re-renders.
  int lastSavedSpineIndex = -1;
  bool progressSavedThisSession = false;  // queues the book for the next sync push on exit
  // A position a bulk sync kept for this book ("Continue from 45% (Phone)?"), offered once after open.
  std::unique_ptr<KeptPosition::Offer> keptOffer;
  bool offerKeptPosition();
  int lastSavedPage = -1;
  int lastSavedPageCount = -1;
  ReaderProgressSaveDebouncer progressSaveDebouncer;
  bool progressSaveRequiredAfterRelayout = false;
  // Adapted from Sichroteph/YACP commit 3f3c5fc42e794c021edb9832856ef98c2d2065b9
  // (MIT): retain one render-only strip instead of reallocating it on every
  // grayscale page. Internal-heap storage is released before section/index work;
  // PSRAM storage remains reusable for the reader activity lifetime.
  HeapByteBuffer grayscaleStripScratch;
  size_t grayscaleStripScratchSize = 0;
  bool grayscaleStripScratchInPsram = false;

  // Reader font the worker lane missed on (a streamed TTF face); workers
  // skip it until the reader fonts reload. Render task or RenderLock.
  int workerLaneMissFontId = 0;

  // Home's cover thumbs for this book, made once per open on the worker core
  // at idle priority after the page has been still for a moment, so returning
  // Home finds them ready. Loop task only.
  struct HomeThumbWorker {
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t done = nullptr;
    HomeCoverThumbs::Specs specs;
    bool attempted = false;
  };
  HomeThumbWorker homeThumbWorker;
  static KNOB_ALIAS(HOME_THUMB_IDLE_MS, homeThumbIdleMs);  // Goodies > Knobs
  void maybeStartHomeThumbWorker();
  static void homeThumbWorkerMain(void* param);
  void waitHomeThumbWorker();

  // A page's first-view image caches (ZIP extract + decode, seconds for a big
  // cover) are built on the worker core below the loop task's priority, so the
  // render task never holds RenderLock through them and input stays live. The
  // page shows placeholders, then redraws once the caches exist.
  struct ImageCacheWorker {
    static constexpr uint8_t MAX_IMAGES = 4;
    struct Item {
      std::unique_ptr<ImageBlock> block;  // copy: the page is gone after its render
      int16_t x = 0;
      int16_t y = 0;
      ImageBlock::CacheBuild result = ImageBlock::CacheBuild::Cancelled;
    };
    Item items[MAX_IMAGES];
    uint8_t count = 0;
    int spine = -1;  // the page the job was started for
    int pageIndex = -1;
    std::unique_ptr<GfxRenderer> renderer;  // offscreen; kept for the session
    HeapByteBuffer frame;                   // PSRAM scratch the decoder draws into
    TaskHandle_t task = nullptr;            // render task (and onExit) only
    SemaphoreHandle_t done = nullptr;
    bool detail = false;  // all scans of progressive JPEGs whose first one is cached
    std::atomic<bool> cancel{false};
    std::atomic<bool> redraw{false};  // worker -> loop: caches ready, draw the page again
  };
  ImageCacheWorker imageCacheWorker;
  // Render task (or loop under RenderLock): true when the missing image caches
  // of `spine`/`pageIndex` are (still) being built in the background and that
  // page should draw placeholders for now.
  // detail (idle only): replaces first-scan caches of progressive JPEGs instead.
  bool startImageCacheWorker(const Page& page, int marginLeft, int marginTop, int spine, int pageIndex,
                             bool detail = false);
  // Idle: starts the worker on the next page (previous after a back turn;
  // both after an open or a jump) so turning onto it draws its images at once.
  // Past a chapter's end it is the next chapter's first page, before its start
  // the previous chapter's last page, when that section file is already on SD.
  // After that, their progressive JPEGs and the shown page's get their detail.
  void prefetchImageCaches();
  const Section* imagePrefetchAnchorSection = nullptr;  // the page the tried bits belong to
  int imagePrefetchAnchorSpine = -1;
  int imagePrefetchAnchorPage = -1;
  uint8_t imagePrefetchTried = 0;   // 1: next page, 2: previous page
  uint8_t imagePrefetchDetail = 0;  // same bits, 4: shown page; pages with images left to check for detail
  bool shownPageHasImages = false;
  bool lastTurnBackward = false;
  int turnFromSpine = -1;  // where the last page turn started
  int turnFromPage = -1;
  static void imageCacheWorkerMain(void* param);
  // Joins a finished job (all of it when cancel), applying its failures.
  // False while it still runs. Render task or onExit; a detail job's caches are
  // only taken over by the idle prefetch, so no page draw waits for the swap.
  bool joinImageCacheWorker(bool cancel);

  // The background section build runs on the UI core, so loop(), input and
  // Wi-Fi keep core 0. It holds RenderLock for one page at a time and stops at
  // a page boundary for input, low heap, completion or failure; loop() joins it
  // and starts it again while the build still wants ticks.
  struct BuildWorker {
    TaskHandle_t task = nullptr;  // loop() and onExit only
    SemaphoreHandle_t done = nullptr;
    std::atomic<bool> stop{false};
  };
  BuildWorker buildWorker;
  static void buildWorkerMain(void* param);
  // One page of the background build; caller owns RenderLock. False once it should stop ticking.
  bool backgroundBuildTick();
  uint32_t spineItemBytes(int spineIndex) const;
  int nextSpineToBuild();  // -1 when nothing is left to lay out ahead
  void queueNextSectionBuild();
  bool nextSectionBuildTick();
  // Joins a finished worker; with stop, asks it to stop and waits. loop() or onExit.
  void joinBuildWorker(bool stop);

  // Draw-ahead on the worker core: right after a page is shown, the next page
  // is drawn into prerenderFrameBuffer with an offscreen renderer and its own
  // glyph decompressor, while the render task stays free. Used when the page's
  // fonts are in memory and no clippings need highlighting; otherwise the idle
  // prerenderNextPage() path runs as before.
  struct DrawAheadWorker {
    std::unique_ptr<GfxRenderer> renderer;
    std::unique_ptr<FontDecompressor> decompressor;
    std::unique_ptr<FontCacheManager> fontCache;
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t done = nullptr;
    std::unique_ptr<Page> page;
    const Section* section = nullptr;
    int spine = -1;
    int pageIndex = -1;
    int fontId = 0;
    int marginTop = 0;
    int marginLeft = 0;
    int contentBottom = 0;
    ReaderRuling ruling;
    uint32_t key = 0;
    bool foregroundBlack = true;
    uint8_t background = 0xFF;
    bool drawn = false;
    bool laneMissed = false;
    bool pending = false;  // a finished draw not yet taken (drawAheadMutex)
  };
  DrawAheadWorker drawAhead;
  SemaphoreHandle_t drawAheadMutex = nullptr;
  static void drawAheadWorkerMain(void* param);
  void runDrawAhead();
  void startDrawAhead(int fontId, int marginTop, int marginLeft, int contentBottom, uint32_t layoutKey);
  // startDrawAhead() for the page after the current one, with the current layout.
  void kickDrawAhead();
  // publish: render task only (RenderLock), moves a finished draw into the
  // prerendered* fields; otherwise the draw is discarded.
  void waitDrawAhead(bool publish);

  bool renderContents(const Page* page, int fontId, int orientedMarginTop, int orientedMarginRight,
                      int orientedMarginBottom, int orientedMarginLeft, bool updatePanel,
                      bool usePrerenderedFrame = false);
  bool ensureGrayscaleStripScratch();
  void releaseGrayscaleStripScratch(bool force = false);
  void drawClippingHighlights(const Page& page, int fontId, int orientedMarginTop, int orientedMarginLeft) const;
  // keep: snapshot what it draws for inkKeptPageEarly().
  void renderStatusBar(bool keep = false) const;
  void refreshChapterGroupEstimate(uint16_t viewportWidth, uint16_t viewportHeight);
  bool resolveChapterGroupPageProgress(int& currentPage, int& pageCount, float& chapterProgress,
                                       bool& pageCountEstimated) const;
  void setPageFootnotes(std::vector<FootnoteEntry> links);
  bool checkNextPageLink();
  bool isNavigationLink(const std::string& href);
  std::optional<bool> probeNavigationDocument(int spineIndex);
  int resolvePageLinkSpine(const std::string& href);
  bool isTocChapterDestination(int targetSpineIndex, const std::string& anchor) const;
  std::string footnotePreviewCacheSuffix(EpubRenderMode renderMode, const std::string& anchor) const;
  void clearFootnotePreviewState();
  // Larger batches are reserved for non-interactive work such as sleep-page preparation.
  static KNOB_ALIAS(BUILD_PAGES_PER_CHUNK, buildChunkPages);  // Goodies > Knobs
  // Interactive builds stop as soon as the requested page is ready and give the
  // main loop a chance to observe input between pages.
  static constexpr int INTERACTIVE_BUILD_PAGES_PER_CHUNK = 1;
  // Ticking one page at a time (checked against RenderLock::peek() and the input-yield flag
  // before every tick) keeps the background build responsive while it works to completion.
  static constexpr int BACKGROUND_BUILD_PAGES_PER_TICK = 1;
  static constexpr int NEXT_SECTION_BUILD_PAGES_LEFT = 2;
  // Two 1 KB parse buffers, about a page of text: keeps the extra sleep-time layout short.
  static constexpr uint32_t SLEEP_FINISH_BUILD_MAX_BYTES = 2048;
  // Its HTML inflate holds RenderLock in one piece, so start it only once the page has sat a while.
  static constexpr unsigned long NEXT_SECTION_BUILD_IDLE_MS = 1500;
  // HTML of the longest split chapter laid out whole ahead of time. Above it the "chapter" is more likely
  // a book with one contents entry, and resting on a page must not spend battery on all of it.
  static constexpr uint32_t SPLIT_CHAPTER_BUILD_MAX_BYTES = 512 * 1024;
  // Pages past the current one built before the deferred font prewarm runs.
  static constexpr int BACKGROUND_PREWARM_PAGES_AHEAD = 2;
  // Show the indexing popup when an initial build must lay out more than this many pages up front
  // (a deep resume/jump into a not-yet-built section), so it isn't a silent wait. Kept independent
  // of the background build so ordinary landings stay popup-free.
  static KNOB_ALIAS(BUILD_POPUP_PAGE_THRESHOLD, popupPages);  // Goodies > Knobs
  // Also show the popup when first building a spine larger than this (uncompressed bytes): its
  // whole HTML must be inflated before page 1 can lay out (the giant single-spine case), which is
  // a multi-second wait. Normal chapters are well under this and stay popup-free.
  static KNOB_ALIAS(BUILD_POPUP_BYTE_THRESHOLD, popupBytes);  // Goodies > Knobs
  // If a build predicted to be fast still has not produced the requested page within this
  // window, show the popup while the blocking build continues.
  static KNOB_ALIAS(BUILD_POPUP_DEADLINE_MS, popupDeadlineMs);  // Goodies > Knobs
  // Only true during the blocking build-to-target phase. The parser retains the callback during
  // background indexing, so this guard prevents it from drawing over an already-visible page.
  bool buildPopupPending = false;
  void showBuildPopup();
  // Remap the cached reading position once the saved paragraph and prior readable watermark are rebuilt
  // (used after a settings change re-paginates a chapter). Returns true if currentPage moved.
  bool isRelayoutCatchUpComplete() const;
  bool isRelayoutCatchUpComplete(const Section& candidate) const;
  bool applyDeferredReposition(bool resumeUsingMatchingCache = false);
  // Saves are suppressed while a footnote preview is on screen so the preview's own
  // position cannot overwrite the reader's. Set allowDuringFootnotePreview for the
  // deliberate on-exit save of the pre-footnote origin, which is the position the
  // suppression exists to protect.
  bool saveProgress(int spineIndex, int currentPage, int pageCount, bool allowDuringFootnotePreview = false,
                    bool hold = false);
  bool queueProgressSave(int spineIndex, int currentPage, int pageCount, bool forceSave = false);
  // Saves the position now, the way onExit() does (the link origin while in a
  // footnote preview). Used before handing off to anything that can silently
  // restart the device, which reboots without running onExit().
  bool saveProgressBeforeRestart();
  // Writes this session's reading time to SD and starts a new session, so a
  // silent restart (which skips onExit()) does not lose it. Only on restart paths.
  void checkpointReadingStatsBeforeRestart();
  bool saveReadingProgress(bool hold = false);
  bool saveLinkStack() const;
  void loadLinkStack();
  void cacheCurrentSectionPosition();
  void pauseReadingPaceTimer(const char* reason = "unknown");
  void resumeReadingPaceTimer(const char* reason = "unknown");
  void armReadingPaceWarmup(const char* reason = "unknown");
  bool forwardPageReadElapsed(uint32_t& seconds, const char* source) const;
  bool currentPageReadingSecondsForStats(uint32_t& seconds, const char* source) const;
  void recordCurrentPageReadingTime(const char* source = "unknown");
  void recordForwardPagePaceSample(uint32_t seconds, const char* source);
  bool getTimeLeftPaceSeconds(float& avgSeconds, const char*& source, uint16_t& sampleCount) const;
  void refreshBookPageEstimate();
  bool estimateRemainingTimeLeftPages(bool bookEstimate, float& remainingPages) const;
  bool estimateTimeLeftSeconds(bool bookEstimate, uint32_t& seconds) const;
  ReaderTimeLeftLabels getSummaryTimeLeft() const;
  bool formatTimeLeftLabel(char* buf, size_t len, bool bookEstimate) const;
  void refreshCachedTimeLeftEstimate();
  void applyBookStatsEditsFromDisk();
  void handleBookStatsReturn(bool returnToReaderMenu);
  void resetCurrentBookStatsAfterDelete();
  void openFileTransfer();
  void openAutoPageTurnIntervalPicker(bool ignoreInitialConfirmRelease = false, bool returnToReaderMenu = false);
  void startClipSelection(const DictionaryClippingRequest* dictionaryRequest = nullptr,
                          bool ignoreInitialBackRelease = false);
  void resetReadingPaceData();
  void resetPageReadingPace();
  void captureGlobalReaderSettings();
  void restoreGlobalReaderSettings();
  void loadBookReaderSettings();
  bool saveCurrentBookReaderSettings();
  // Moves this book's own reader settings into the global ones, so the book
  // follows them again. The page on screen does not change.
  bool promoteBookReaderSettingsToGlobal();
  void saveDictionaryFontForBook(const char* familyName, uint8_t pointSize);
  void persistReaderSdFontSettings();
  bool saveGlobalSettingsPreservingBookOverrides();
  bool beginGlobalSettingsEdit();
  void endGlobalSettingsEdit();
  static void saveReaderOptionsForBook(void* ctx);
  static void saveDictionaryFontForBookReader(void* ctx, const char* familyName, uint8_t pointSize);
  static void persistReaderSdFontSettingsForBook(void* ctx);
  static void saveGlobalSettingsForBookReader(void* ctx);
  static void beginGlobalSettingsEditForBookReader(void* ctx);
  static void endGlobalSettingsEditForBookReader(void* ctx);
  // Jump to a percentage of the book (0.0-100.0, two decimals meaningful), mapping it to spine and page.
  void jumpToPercent(float percent);
  void jumpToStablePage(uint32_t page);
  void reindexCurrentSection();
  void prepareCurrentSectionForRelayout();
  void executeReaderQuickAction(CrossPointSettings::LONG_PRESS_MENU_ACTION action,
                                bool dictionaryLookupFramebufferContainsPage = true,
                                QuickLockTrigger quickLockTrigger = QuickLockTrigger::LongMenu);
  void openQuickActionsPopup();
  void executeFootnoteQuickAction(bool suppressInitialPowerRelease = false);
  void openFootnoteSelect(bool returnToReaderMenu, bool suppressInitialPowerRelease = false);
#if CROSSDINK_APP_CAP_TOUCH
  bool handlePinchFontResize();
  void resetPinchFontGesture();
  void buildFootnoteTouchTargets(const Page& page, int fontId, int orientedMarginTop, int orientedMarginLeft);
  bool handleTouchFootnoteLink(int touchX, int touchY);
#endif
  void suppressPowerShortcutRelease();
  bool consumeLongPowerButtonRelease();
  bool consumeLongPowerButtonHold();
  bool executeShortPowerButtonAction();
  bool executeLongPowerButtonAction();
  void handleClippingJump(const ClippingJumpResult& clipping);
  bool handleTouchDictionaryLookup();
  // Opens the full-screen viewer on the picture at (x, y) of the page, or on its largest one. Without one: false when
  // `automatic`, else a toast.
  bool openImageZoom(bool automatic = false, int x = -1, int y = -1);
  void openWordSelect(bool framebufferContainsPage, int initialTouchX = -1, int initialTouchY = -1,
                      bool autoLookupInitialWord = false);
  std::unique_ptr<Page> reloadDictionaryLookupPage(int pageOffset = 0);
  static std::unique_ptr<Page> reloadDictionaryLookupPageCallback(void* context, int pageOffset);
  void onReaderMenuConfirm(EpubReaderMenuAction action, bool returnToReaderMenu = false,
                           const PendingOverlayResume* replacementResume = nullptr);
  // Opens the reader menu for the current position (short-press Confirm)
  void openReaderMenu();
  void applyOrientation(uint8_t orientation);
  bool handleEndOfBookPageTurn(bool isForwardTurn);
  void requestManualPageTurn(bool isForwardTurn, const char* source);
  bool drainPendingManualPageTurn();
  // Also cancels a running AA pass; `aaReason` names the event in the log.
  void clearPendingManualPageTurns(bool requestRecoveryRedraw = true, const char* aaReason = "turns-cleared");
  void cancelGrayscalePass(const char* reason);
  // Render task: true when the AA pass should stop at `checkpoint` (a queued
  // turn or a cancel event since the render began). Flags a recovery redraw.
  bool grayscalePassCancelled(const char* checkpoint);
  void finishManualPageTurnBrakeIfReady();
  bool isAtBookStart() const;
  void pageTurn(bool isForwardTurn, const char* source = "unknown");
  float getCurrentBookProgressPercent(float unavailable = 0.0f) const;
  // For screens: counts the shown page as read, like Home; 100 only on the last page of the book.
  float getDisplayBookProgressPercent() const;
  // Caller holds RenderLock. Matches the status bar's chapter-group title.
  std::string currentChapterTitle() const;
  int currentChapterTocIndex() const;  // -1: none
#if CROSSDINK_APP_CAP_TOUCH
  // The part a nested chapter belongs to, for the frontlight drawer; filled while a page is idle.
  struct ChapterParent {
    int spine = -1;
    int next = -1;  // contents entry to look at next; -1 when done
    uint8_t level = 0;
    std::string title;
  };
  ChapterParent chapterParent;
  void findChapterParent();
#endif
  void updateRecentBookEntry() const;
  void initializeCompletionPromptTrigger();
  bool isAtOrPastCompletionTrigger() const;
  bool shouldQueueCompletionPromptOnChapterExit() const;
  void queueCompletionPromptIfNeeded();
  void setBookCompleted(bool isCompleted);
  void showCompletedFeedback(bool isCompleted);
  void showTiltPageTurnFeedback(bool enabled);
  // Shared dismissal rule for the transient bookmark/completed/tilt confirmations.
  bool transientFeedbackDismissed(unsigned long showTimeMs) const;
  void toggleHomeButtonInReader();
  void showRenderModeToast(uint8_t renderMode);
  void showSafeModeToast();
  bool storeRenderModeToastRegion(const char* msg);
  void drawRenderModeToastBuffer(const char* msg);
  bool restoreRenderModeToastRegion();

  // Footnote navigation
  void navigateToHref(const std::string& href, bool savePosition = false, bool preferFootnotePreview = false);
  bool restoreSavedPosition(int deferredDepth = 0);

  BookLoadingFeedback openingFeedback;
  bool firstPageShown = false;  // Ghost Busters run on the first one after opening
  bool showOpeningFeedback() {
    if (!openingFeedback.showIfDue(renderer)) return false;
    pagesUntilFullRefresh = 0;
    return true;
  }

 public:
  explicit EpubReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::unique_ptr<Epub> epub,
                              const BookReaderSettingsData& readerSettings, int initialRefreshCountdown,
                              bool cleanImageBaseOnEntry = false, bool skipRecentBookUpdateOnEntry = false,
                              BookLoadingFeedback openingFeedback = {})
      : Activity("EpubReader", renderer, mappedInput),
        epub(std::move(epub)),
        initialBookReaderSettings(readerSettings),
        pagesUntilFullRefresh(initialRefreshCountdown),
        cleanImageBasePending(cleanImageBaseOnEntry),
        skipRecentBookUpdateOnEntry(skipRecentBookUpdateOnEntry),
        openingFeedback(openingFeedback) {}
  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override {
    if (!saveReadingProgress()) LOG_ERR("PEVT", "Reader progress save failed before sleep");
    pluginEvents.poll(getCurrentBookPath());
    pluginEvents.flush(getCurrentBookPath());
  }
  void onCovered() override {
    smoothFullSwingPending = true;
    // Menus over a Noflash page get the longer repaint (driver keys it on smooth gray).
    renderer.setSmoothGray(SETTINGS.textAntiAliasing == CrossPointSettings::TEXT_AA_SMOOTH);
    // An overlay's text AA must not be read as this page's Night Mode picture masks.
    renderer.setInvertedImageGray(false);
    waitDrawAhead(/*publish=*/false);
  }
  void loop() override;
  void render(RenderLock&& lock) override;
  bool handleTwoFingerSwipeAction(CrossPointSettings::TWO_FINGER_SWIPE_ACTION action) override;
  bool handleTwoFingerRotation(bool clockwise) override;
  bool prepareManualRefresh() override {
    pagesUntilFullRefresh = -1;
    cleanImageBasePending = true;
    return true;
  }
  bool preventAutoSleep() override { return automaticPageTurnActive; }
  uint32_t msUntilTimedWork() const override;
  // Hold the loop hot while a section build (current or next chapter) is running; it ticks to completion.
  // Caller must own RenderLock: render() can replace or finalize section.
  bool sectionBuildWantsTick() const { return (section && section->isBuilding()) || nextSectionWantsTick(); }
  bool nextSectionWantsTick() const;
  bool backgroundSectionBuildHasHeap();
  void idlePrewarmNextPage();
  bool locateOldClippings();
  struct ClippingLookup {
    const Section* section = nullptr;  // the page being searched
    int spine = -1;
    int page = -1;
    size_t next = 0;     // clipping to try next
    bool found = false;  // a redraw is due once all were tried
  } clippingLookup;
  void prerenderNextPage();
  void clearPrerenderedPage();
  std::unique_ptr<Page> takePrerenderedPage(uint32_t layoutKey);
  void prewarmNextPageFonts(const char* when);
  bool skipLoopDelay() override {
    // A press waiting for a possible second one fires on the fast tick.
    return readerButtonShortcuts.pending() ||
           (sectionBuildWantsTick() && !backgroundBuildPausedForLowMemory && !buildWorker.task &&
            !backgroundBuildYieldForInput.load(std::memory_order_relaxed));
  }
  bool isReaderActivity() const override { return true; }
  bool isBookReaderActivity() const override { return true; }
  bool usesMenuButtonOrientation() const override;
  bool isEpubReaderActivity() const override { return true; }
  bool checkpointForUsbSync() { return saveProgressBeforeRestart(); }
  void onInputLockChanged(bool locked) override;
  void cancelOptionalRenderWork(const char* reason) override {
    // goToSleep() and the sleep-time sync push call this right before onExit().
    if (strstr(reason, "sleep")) exitingForSleep = true;
    cancelGrayscalePass(reason);
  }
  bool handleQuickLockUnlock(QuickLockTrigger trigger) override;
  bool canSnapshotForSleepOverlay() const override { return true; }
  bool flushProgressForSync() override;
  bool flushHeldProgress() override {
    if (!epub) return false;
    const bool pending = progressSaveDebouncer.hasPending() || footnoteDepth > 0;
    saveProgressBeforeRestart();
    return pending;
  }
  bool allowPowerAsConfirmInReaderMode() const override { return quickActionsPopup.isActive(); }
  bool blocksGlobalInput() const override { return quickActionsPopup.isActive(); }
  bool handleShortcutAction(CrossPointSettings::SHORT_PWRBTN action) override;
  bool openReaderSettingsMenu() override {
    if (!epub) {
      return false;
    }
    openReaderMenu();
    return true;
  }
  bool handleShortcutAction(uint8_t action) override;
  std::string getCurrentBookPath() const override { return epub ? epub->getPath() : std::string{}; }
  std::string getCurrentBookTitle() const override { return epub ? epub->getTitle() : std::string{}; }
  bool getFrontlightPanelBookDetails(FrontlightPanelBookDetails& details) override;
  std::unique_ptr<Activity> createFrontlightReadingStatsActivity() override;
  void onFrontlightPanelOpened() override;
  void onFrontlightPanelClosed() override;
  void onBackdropRenderedForOverlay() override { pageShownAtMs = 0UL; }
  void persistGlobalSettings() override { saveGlobalSettingsPreservingBookOverrides(); }
  bool onFrontlightGlobalSettingsOpened() override { return beginGlobalSettingsEdit(); }
  void onFrontlightGlobalSettingsClosed() override { endGlobalSettingsEdit(); }
  bool handleFrontlightPanelResult(const FrontlightPanelResult& result) override;
  bool handleExternalReaderMenuAction(uint8_t action) override;
  bool restorePendingOverlay(const PendingOverlayResume& resume) override;
  void setAutoPageTurnIntervalSeconds(uint16_t seconds);
  uint16_t getAutoPageTurnIntervalSeconds() const;

  // Renders the last saved page to the frame buffer without flushing to display.
  // Used by SleepActivity to prepare the background for the overlay sleep mode.
  // Returns false if the page cannot be loaded (missing cache / file error).
  static bool drawCurrentPageToBuffer(const std::string& filePath, GfxRenderer& renderer);
  // Prepare Books While Charging: lays out every chapter this book still lacks, with the
  // settings the reader would open it with, last-read chapter first. Checks stop between
  // pages; the pages of an unfinished chapter are kept. Returns the chapters it built.
  static int prepareChapters(const std::string& filePath, GfxRenderer& renderer, const std::atomic<bool>& stop);
  static BookReaderSettingsData readBookReaderSettings(const Epub& epub);
  static bool needsBookCssAtOpen(const BookReaderSettingsData& settings);
  // Home's tap on the book whose page the reader kept at its last close: inks that page with
  // a deferred Fast refresh before the book loads, so the waveform overlaps the open. The
  // reader's first page skips its own refresh when it composes the same pixels. Main loop,
  // render lock held; false (nothing drawn) when no kept page fits.
  static bool inkKeptPageEarly(GfxRenderer& renderer, const std::string& bookPath);
  // Whether the reader lays this book out in landscape: its own orientation
  // override, else the global setting. Picks the section cache that position
  // sync reads outside the reader.
  static bool bookUsesLandscapeLayout(const Epub& epub);
  static uint8_t loadBookRenderMode(const std::string& filePath);
  static uint8_t loadBookRenderMode(const Epub& epub);
  static bool saveBookRenderMode(const std::string& filePath, uint8_t renderMode);
  static bool resetBookReaderSettings(const std::string& filePath);
  ScreenshotInfo getScreenshotInfo() const override;
};
