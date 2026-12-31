#pragma once
#include <HalDisplay.h>
#include <ScreenInsets.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "./FileBrowserActivity.h"
#include "AppCapabilities.h"
#include "CrossPointSettings.h"
#include "QuickActions.h"
#include "activities/Activity.h"
#include "activities/home/RecentBookProgress.h"
#include "activities/reader/BookReadingStats.h"
#include "activities/reader/GlobalReadingStats.h"
#include "components/CoverGridHomeUi.h"
#include "components/HomeCoverThumbs.h"
#include "components/OptionPopup.h"
#include "components/PackHomeUi.h"
#include "components/themes/BaseTheme.h"
#include "util/ButtonNavigator.h"

struct RecentBook;

class HomeActivity final : public Activity {
 public:
  // Keep one rendered carousel frame in RAM. Additional frames remain available
  // through the SD snapshot cache and are paged in on demand.
  static constexpr int kCarouselFrameCount = 1;
  // Must be >= LyraCarouselMetrics::values.homeRecentBooksCount (asserted in .cpp)
  static constexpr int kMaxCachedBooks = 3;

 private:
#ifdef SIMULATOR
  friend struct PluginCatalogSmokeTest;
#endif
  ButtonNavigator buttonNavigator;
  std::unique_ptr<CoverGridHomeUi> coverGridUi;
  // The active theme pack's home.json Home; takes the place of the base theme's.
  std::unique_ptr<PackHomeUi> packHomeUi;
  bool gridHasContinueReading = false;
  int selectorIndex = 0;
  int lastCarouselBookIndex = 0;  // remembered position when leaving carousel row
  int carouselCoverTouchDownIndex = -1;
#if CROSSDINK_APP_CAP_TOUCH
  int heldCoverIndex = -1;  // book whose cover the finger went down on
#endif
  bool carouselCoverTouchDownWasSelected = false;
  // Touch menus use a momentary pressed state. Keep it separate from the
  // keyboard selection so a returned Home screen cannot retain an icon tint.
  int carouselMenuTouchDownIndex = -1;
  bool recentsLoading = false;
  bool recentsLoaded = false;
  bool firstRenderDone = false;
  // Silent restarts keep the panel's previous frame. The first Home paint may
  // need a clean waveform so X4 panels do not diff against a WiFi screen.
  HalDisplay::RefreshMode initialRefreshMode = HalDisplay::FAST_REFRESH;
  bool hasReadingStats = false;
  bool hasBookmarks = false;
  bool hasClippings = false;
  bool hasPlugins = false;
  bool minimalMenuOpen = false;
  bool minimalSuppressInitialFrontRelease = false;
  bool homeBookSwapLongPressHandled = false;
  bool quickActionsLongPowerHandled = false;
  int minimalMenuIndex = 0;
  int minimalHomeNavIndex = -1;
  bool coverRendered = false;      // Track if cover has been rendered once
  bool coverBufferStored = false;  // Track if cover buffer is stored
  // Cached cover pixels already include Dark Mode's image-polarity correction.
  // They must be redrawn rather than reused when the output polarity changes.
  bool coverBufferInverted = false;
  // Home can be entered while Back is still held (e.g. leaving Settings with
  // Back): ignore that stale release until a fresh press is seen here.
  bool backPressSeen = false;
  OptionPopup quickActionsPopup;
  uint8_t* coverBuffer = nullptr;  // HomeActivity's own buffer for cover image
  size_t coverBufferSize = 0;      // Bytes allocated to coverBuffer
  // Logical rect last passed to drawRecentBookCover. The cover snapshot only
  // needs to cover this region, not the entire framebuffer, so we cache the
  // tile instead of all 48 KB. Set in render() before the call.
  int coverRectX = 0;
  int coverRectY = 0;
  int coverRectW = 0;
  int coverRectH = 0;
  float currentBookProgressPercent = -1.0f;
  RecentBookProgress::SyncMark currentBookSyncMark;
  // Where the last frame put the highlighted book's KOSync badge, and which one
  // (width 0: none, or a carousel frame from the cache).
  Rect syncBadgeBox;
  RecentBookProgress::SyncBadge syncBadgeShown = RecentBookProgress::SyncBadge::None;
  int syncBadgeBook = -1;  // the book syncBadgeBox belongs to
  std::string currentBookChapterTitle;
  BookReadingStats currentBookStats;
  GlobalReadingStats globalStats;
  GlobalReadingStats allDevicesGlobalStats;  // Valid only after ensureAllDevicesStats().
  std::optional<bool> syncedStatsPresent;    // Read through showAllDevicesStats().
  bool allDevicesStatsLoaded = false;

  // Per-book stats and progress cached at onEnter() to avoid SD reads during navigation.
  std::array<BookReadingStats, kMaxCachedBooks> cachedBookStats{};
  std::array<float, kMaxCachedBooks> cachedBookProgress{};
  std::array<RecentBookProgress::SyncMark, kMaxCachedBooks> cachedBookSyncMarks{};
  bool bookStatsCached = false;

  uint8_t* carouselFrames[kCarouselFrameCount] = {};
  bool carouselFramesReady = false;
  bool carouselFramesInverted = false;
  bool carouselWarmupPending = false;
  bool frontlightPanelCovered = false;  // Stats or Settings ran inside the light drawer.
  ScreenInsets insetsBeforeFrontlightPanel;
  uint8_t themeBeforeFrontlightPanel = 0;
  uint8_t scaleBeforeFrontlightPanel = 0;
  uint8_t statusSizeBeforeFrontlightPanel = 0;
  char themePackBeforeFrontlightPanel[sizeof(CrossPointSettings::uiThemePack)] = {};

  std::vector<RecentBook> recentBooks;
  const HomeMenuItem initialMenuItem;
  std::string initialBookPath;

  void openBook(const std::string& path);
  void onFileBrowserOpen();
  void onMinimalBrowseOpen();
  void onContinueReading();
  void onLibraryOpen();
  void onSettingsOpen();
  void onFileTransferOpen();
  void onGoodiesOpen();
  void onPluginsOpen();
  void onReadingStatsOpen();
  void onSavedItemsOpen();

  int getMenuItemCount() const;
  bool storeCoverBuffer();    // Store frame buffer for cover image
  bool restoreCoverBuffer();  // Restore frame buffer from stored cover
  void freeCoverBuffer();     // Free the stored cover buffer
  void invalidateCoverCache();
  void invalidatePolarityMismatchedCaches();
  void preRenderCarouselFrames();
  void freeCarouselFrames();
  bool allocateCarouselFrameSlots(int targetFrameCount);
  bool saveCarouselFrameToDisk(uint64_t cacheKeyHash, int bookCount, int bookIdx, int slotIdx);
  bool loadCarouselFrameFromDisk(uint64_t cacheKeyHash, int bookCount, int bookIdx, int slotIdx);
  int chooseCarouselEvictionSlot(int centerIdx, int bookCount,
                                 std::optional<int> protectedBookIdx = std::nullopt) const;
  // Around a theme's book draw: the highlighted book's KOSync badge, and where it went.
  void beginSyncBadge();
  void endSyncBadge();
  RecentBookProgress::SyncBadge syncBadgeFor(int idx) const;
  void renderCarouselFrameToCurrentBuffer(int bookIdx);
  void renderCarouselFrame(int bookIdx, int slotIdx);
  int getHighlightedBookIndex() const;
  int getVisibleRecentBookCount() const;
  bool canSwapHomeBook() const;
  void showNextRecentBookOnHome();
  void updateHighlightedBookContext();
  void loadRecentBooks(int maxBooks);
  void fillCoverGridFromLibrary();
  // Returns true when a cover path was newly resolved, so Home needs a repaint.
  bool loadCoverGridThumbnails();
  void activateCoverGridSelection();
#if CROSSDINK_APP_CAP_TOUCH
  // Holding a book cover opens the book's action menu.
  bool handleCoverLongPress();
  void showBookActionMenu(size_t index);
  void openBookDialog(std::unique_ptr<Activity>&& child, ActivityResultHandler handler);
  // Starts Home over with this book selected: an action can change covers, stats and Recents.
  void reloadAfterBookAction(const std::string& bookPath);
#endif
  void beginPackHome();
  void activatePackSelection();
  // Opens a pack Home or user page entry; path: its card path or page id.
  void openPackEntry(ThemePackHome::Action action, const char* path);
  // The cover slots of Cover Grid or a pack Home, which size covers from their own layout.
  HomeCoverSlots* coverSlots() const;
  void loadAllBookStats();
  void loadRecentCovers(int coverHeight);

  // Missing cover thumbs are made on the worker core so Home stays drawn and
  // responsive; the covers appear on the render after the job.
  struct CoverJob {
    std::string path;
    size_t bookIdx = 0;
    HomeCoverThumbs::Specs specs;
    bool generated = false;
    bool coverMissing = false;
  };
  struct CoverWorker {
    TaskHandle_t task = nullptr;        // render task
    SemaphoreHandle_t done = nullptr;   // given by the task when it ends
    std::atomic<bool> finished{false};  // set by the task before done
    std::atomic<bool> cancel{false};
    std::vector<CoverJob> jobs;  // the task's while it runs
    bool psramStack = false;     // the task parks; joinCoverWorker() deletes it
  };
  CoverWorker coverWorker;
  // Cover grid slot sizes changed while a job ran: load again after it.
  bool coverReloadPending = false;
  void queueMissingThumbs(std::vector<CoverJob>& jobs, size_t bookIdx, const HomeCoverThumbs::Specs& specs);
  void startCoverWorker(std::vector<CoverJob>&& jobs);
  static void coverWorkerMain(void* param);
  void runCoverJobs();
  void joinCoverWorker(bool cancel);
  void applyCoverJobs();
  void reloadGlobalStats();
  bool showAllDevicesStats();
  const GlobalReadingStats& ensureAllDevicesStats();

  // Background Library indexing starts once Home's own boot work (first frames,
  // covers, carousel warmup) is done, pauses while Home renders or sees input,
  // and resumes after this long without further input.
  static constexpr unsigned long LIBRARY_PREWARM_RESUME_MS = 500;
  // Start anyway after this long if a theme never reports its covers loaded.
  static constexpr unsigned long LIBRARY_PREWARM_SETTLE_FALLBACK_MS = 3000;
  unsigned long lastInputMs = 0;
  unsigned long enteredAtMs = 0;
  bool inputSinceEnter = false;
  // Written by the render task, read by the loop.
  std::atomic<bool> homeRendering{false};
  std::atomic<bool> bootWorkSettled{false};
  bool libraryPrewarmHandOff = false;

 public:
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem initialMenuItemValue = HomeMenuItem::NONE,
                        HalDisplay::RefreshMode initialRefreshModeValue = HalDisplay::FAST_REFRESH,
                        std::string initialBookPathValue = {})
      : Activity("Home", renderer, mappedInput),
        initialRefreshMode(initialRefreshModeValue),
        initialMenuItem(initialMenuItemValue),
        initialBookPath(std::move(initialBookPathValue)) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
  bool repaintSyncBadge() override;
  bool allowPowerAsConfirmInReaderMode() const override { return quickActionsPopup.isActive(); }
  bool blocksGlobalInput() const override { return quickActionsPopup.isActive(); }
  bool handleShortcutAction(CrossPointSettings::SHORT_PWRBTN action) override;
  std::string getCurrentBookPath() const override;
  std::string getCurrentBookTitle() const override;
  std::unique_ptr<Activity> createFrontlightReadingStatsActivity() override;
  void onFrontlightPanelOpened() override;
  void onFrontlightPanelCovered() override { frontlightPanelCovered = true; }
  void onFrontlightPanelClosed() override;
  bool handleFrontlightPanelResult(const FrontlightPanelResult& result) override;
  void onUserInput() override;
  bool preventAutoSleep() override;
};
