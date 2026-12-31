#include "HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <Epub/PsramWorker.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <JpegToBmpConverter.h>
#include <Knobs.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <LibraryScanPolicy.h>
#include <Memory.h>
#include <MemoryBudget.h>
#include <PerfLog.h>
#include <PngToBmpConverter.h>
#include <Serialization.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "../reader/BookReadingStats.h"
#include "../reader/BookStatsActivity.h"
#include "../reader/BookStatsTracking.h"
#include "../reader/DailyReadingStats.h"
#include "../reader/EpubReaderUtils.h"
#include "BookActions.h"
#include "BookmarkStore.h"
#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "FilenameFontSystem.h"
#include "GlobalActions.h"
#include "KOReaderCredentialStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "PackPageActivity.h"
#include "RecentBookProgress.h"
#include "RecentBooksStore.h"
#include "SavedItemsHomeActivity.h"
#include "TaskCores.h"
#include "activities/library/LibraryPrewarm.h"
#include "activities/reader/KOSyncAuto.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/HomeCoverThumbs.h"
#include "components/KOSyncBadge.h"
#include "components/ThemePack.h"
#include "components/Toast.h"
#include "components/UITheme.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/lyra/Lyra3CoversTheme.h"
#include "components/themes/lyra/LyraCarouselTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"
#if CROSSDINK_GOODIES
#include "activities/goodies/GoodiesActivity.h"
#endif

namespace {
constexpr uint32_t CAROUSEL_CACHE_MAGIC = 0x43434152;  // "CCAR"
// Cached frames contain only carousel artwork. Bump this whenever its
// rendering changes so stale snapshots are rebuilt after OTA.
constexpr uint16_t CAROUSEL_CACHE_VERSION = 10;
constexpr char LEGACY_CAROUSEL_CACHE_PATH[] = "/.crossdink/home_carousel_cache.bin";
constexpr char CAROUSEL_CACHE_TMP_PATH[] = "/.crossdink/home_carousel_cache.tmp";
constexpr uint32_t CAROUSEL_FRAME_MIN_FREE_AFTER_ALLOC = 64U * 1024U;
constexpr uint32_t CAROUSEL_FRAME_MIN_MAX_ALLOC_AFTER_ALLOC = 24U * 1024U;
KNOB_ALIAS(HOME_BOOK_SWAP_LONG_PRESS_MS, homeBookSwapMs);  // Goodies > Knobs
constexpr int HOME_BOOK_SWAP_RECENT_COUNT = 2;

enum class HomeMenuAction {
  BrowseFiles,
  ContinueReading,
  Library,
  Plugins,
  ReadingStats,
  Bookmarks,
  FileTransfer,
  Settings,
  Goodies,
};

struct HomeMenuEntry {
  const char* label;
  UIIcon icon;
  HomeMenuAction action;
};

struct HomeMenuEntries {
  static constexpr int kCapacity = 9;
  std::array<HomeMenuEntry, kCapacity> entries{};
  int count = 0;

  void push(const HomeMenuEntry& entry) {
    if (count >= kCapacity) return;
    entries[count++] = entry;
  }

  int size() const { return count; }

  const HomeMenuEntry& operator[](int index) const { return entries[index]; }
};

bool containsPoint(const Rect& rect, const int x, const int y) {
  return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
}

struct CarouselCacheHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t frameCount;
  uint32_t frameBufferSize;
  uint64_t keyHash;
  uint16_t screenWidth;
  uint16_t screenHeight;
  uint16_t centerCoverW;
  uint16_t centerCoverH;
  uint16_t sideCoverW;
  uint16_t sideCoverH;
};

uint64_t fnvHash64(const std::string& s) {
  uint64_t hash = 14695981039346656037ull;
  for (char c : s) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 1099511628211ull;
  }
  return hash;
}

bool hasAnyBookStats(const BookReadingStats& stats) {
  return stats.sessionCount > 0 || stats.totalReadingSeconds > 0 || stats.totalPagesTurned > 0 || stats.isCompleted ||
         stats.startDate.isValid() || stats.finishedDate.isValid();
}

bool hasAnyGlobalStats(const GlobalReadingStats& stats) {
  return stats.totalSessions > 0 || stats.totalReadingSeconds > 0 || stats.totalPagesTurned > 0 ||
         stats.completedBooks > 0 || stats.displayLongestReadingStreak() > 0;
}

bool hasHeapForCarouselFrameCache() {
  return ESP.getFreeHeap() >= CAROUSEL_FRAME_MIN_FREE_AFTER_ALLOC &&
         ESP.getMaxAllocHeap() >= CAROUSEL_FRAME_MIN_MAX_ALLOC_AFTER_ALLOC;
}

std::string getRecentBookCachePath(const RecentBook& book) {
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub::resolveCachePathForFilePath(book.path, "/.crossdink");
  }
  if (FsHelpers::hasXtcExtension(book.path)) {
    return "/.crossdink/xtc_" + std::to_string(std::hash<std::string>{}(book.path));
  }
  if (FsHelpers::hasTxtExtension(book.path) || FsHelpers::hasMarkdownExtension(book.path)) {
    return "/.crossdink/txt_" + std::to_string(std::hash<std::string>{}(book.path));
  }
  return "";
}

// The helpers below take the book's getRecentBookCachePath(): resolving it costs card lookups.
BookReadingStats visibleRecentBookStats(const std::string& cachePath, const BookReadingStats& stats) {
  if (!BookStatsTracking::isEnabled(cachePath)) {
    BookReadingStats paceOnly;
    paceOnly.setAverageForwardPageMillis(stats.averageForwardPageMillis());
    paceOnly.paceSampleCount = stats.paceSampleCount;
    paceOnly.estimatedTimeLeftSeconds = stats.estimatedTimeLeftSeconds;
    return paceOnly;
  }
  return stats;
}

BookReadingStats loadRecentBookStats(const RecentBook& book, const std::string& cachePath) {
  if (!FsHelpers::hasEpubExtension(book.path) && !FsHelpers::hasXtcExtension(book.path)) {
    return BookReadingStats{};
  }

  return visibleRecentBookStats(cachePath, BookReadingStats::load(cachePath));
}

float loadRecentBookProgress(const RecentBook& book, const std::string& cachePath, RecentBookProgress::SyncMark* mark) {
  return FsHelpers::hasEpubExtension(book.path) ? RecentBookProgress::loadCachedEpubPercentAt(cachePath, mark)
                                                : RecentBookProgress::loadPercent(book);
}

float loadRecentBookProgress(const RecentBook& book, RecentBookProgress::SyncMark* mark) {
  return loadRecentBookProgress(book, getRecentBookCachePath(book), mark);
}

RecentBookProgress::SyncBadge homeSyncBadge(const RecentBook& book, const float progress,
                                            const RecentBookProgress::SyncMark& mark) {
  // Credentials first: the cache path costs a book tail read the first time.
  if (!FsHelpers::hasEpubExtension(book.path) || !KOREADER_STORE.hasCredentials()) {
    return RecentBookProgress::SyncBadge::None;
  }
  return RecentBookProgress::syncBadge(Epub::cachePathForFilePath(book.path, "/.crossdink"), progress, mark);
}

std::string loadEpubHighlightedChapterTitle(const std::string& cachePath, const float bookProgress) {
  std::string title;
  if (RecentBookProgress::rememberedChapterTitle(cachePath, bookProgress, title)) return title;
  EpubReaderUtils::Progress progress;
  if (!EpubReaderUtils::loadProgressFromCachePath("HOME", cachePath, progress)) {
    return {};
  }

  // This metadata owner contains several strings and file handles. Keep it off
  // the small activity stack, and never parse/index a book just to paint Home.
  auto metadata = makeUniqueNoThrow<BookMetadataCache>(cachePath);
  if (!metadata) {
    LOG_ERR("HOME", "Cannot allocate chapter metadata");
    return {};
  }
  if (!metadata->load() || progress.spineIndex >= metadata->getSpineCount()) return {};
  const int tocIndex = metadata->getSpineEntry(progress.spineIndex).tocIndex;
  if (tocIndex < 0 || tocIndex >= metadata->getTocCount()) return {};
  title = metadata->getTocEntry(tocIndex).title;
  RecentBookProgress::rememberChapterTitle(cachePath, bookProgress, title);
  return title;
}

void updateRecentBookCover(const RecentBook& book) {
  if (!RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath, book.coverState)) {
    LOG_ERR("HOME", "failed to update recent book metadata: %s", book.path.c_str());
  }
}

void markCoverMissing(RecentBook& book) {
  book.coverBmpPath.clear();
  book.coverState = RecentBook::CoverState::Missing;
  updateRecentBookCover(book);
}

bool hasThumbnailPlaceholder(const std::string& coverBmpPath) {
  return coverBmpPath.find("[WIDTH]") != std::string::npos || coverBmpPath.find("[HEIGHT]") != std::string::npos;
}

std::string getReusableCoverPath(const RecentBook& book) {
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crossdink").getThumbBmpPath();
  }
  if (FsHelpers::hasXtcExtension(book.path)) {
    return Xtc(book.path, "/.crossdink").getThumbBmpPath();
  }
  return book.coverBmpPath;
}

bool ensureReusableCoverPath(RecentBook& book) {
  if (book.coverState == RecentBook::CoverState::Missing || hasThumbnailPlaceholder(book.coverBmpPath)) {
    return false;
  }

  const std::string reusablePath = getReusableCoverPath(book);
  if (reusablePath.empty() || reusablePath == book.coverBmpPath) {
    return false;
  }

  book.coverBmpPath = reusablePath;
  updateRecentBookCover(book);
  return true;
}

const char* savedItemsLabel(bool hasBookmarks, bool hasClippings) {
  if (hasBookmarks && hasClippings) return tr(STR_BOOKMARKS_AND_CLIPPINGS);
  if (hasClippings) return tr(STR_CLIPPINGS);
  return tr(STR_BOOKMARKS);
}

void appendHomeMenuItems(HomeMenuEntries& items, bool hasPlugins, bool hasReadingStats, bool hasBookmarks,
                         bool hasClippings) {
  items.push({tr(STR_BROWSE_FILES), Folder, HomeMenuAction::BrowseFiles});
  items.push({tr(STR_LIBRARY), Library, HomeMenuAction::Library});

  if (hasPlugins) {
    items.push({tr(STR_PLUGINS), UIIcon::Plugins, HomeMenuAction::Plugins});
  }
  if (hasReadingStats) {
    items.push({tr(STR_READING_STATS), Chart, HomeMenuAction::ReadingStats});
  }
  if (hasBookmarks || hasClippings) {
    items.push({savedItemsLabel(hasBookmarks, hasClippings), BookmarkIcon, HomeMenuAction::Bookmarks});
  }

  items.push({tr(STR_FILE_TRANSFER), Transfer, HomeMenuAction::FileTransfer});
  items.push({tr(STR_SETTINGS_TITLE), Settings, HomeMenuAction::Settings});
#if CROSSDINK_GOODIES
  items.push({tr(STR_GOODIES), Flask, HomeMenuAction::Goodies});
#endif
}

HomeMenuEntries buildHomeMenuItems(bool hasPlugins, bool hasReadingStats, bool hasBookmarks, bool hasClippings) {
  HomeMenuEntries items;
  appendHomeMenuItems(items, hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
  return items;
}

HomeMenuEntries buildMinimalMenuItems(bool hasPlugins, bool hasReadingStats, bool hasBookmarks, bool hasClippings) {
  HomeMenuEntries items;
  if (SETTINGS.isLibraryFileBrowserSwapped()) {
    items.push({tr(STR_BROWSE_FILES), Folder, HomeMenuAction::BrowseFiles});
  } else {
    items.push({tr(STR_LIBRARY), Library, HomeMenuAction::Library});
  }

  if (hasPlugins) {
    items.push({tr(STR_PLUGINS), UIIcon::Plugins, HomeMenuAction::Plugins});
  }
  if (hasBookmarks || hasClippings) {
    items.push({savedItemsLabel(hasBookmarks, hasClippings), BookmarkIcon, HomeMenuAction::Bookmarks});
  }
  if (hasReadingStats) {
    items.push({tr(STR_READING_STATS), Chart, HomeMenuAction::ReadingStats});
  }

  items.push({tr(STR_FILE_TRANSFER), Transfer, HomeMenuAction::FileTransfer});
#if CROSSDINK_GOODIES
  items.push({tr(STR_GOODIES), Flask, HomeMenuAction::Goodies});
#endif
  return items;
}

HomeMenuEntries buildSelectableHomeMenuItems(bool hasPlugins, bool hasReadingStats, bool hasBookmarks,
                                             bool hasClippings, bool includeContinueReading) {
  HomeMenuEntries items;
  if (includeContinueReading) {
    items.push({tr(STR_CONTINUE_READING), Book, HomeMenuAction::ContinueReading});
  }
  appendHomeMenuItems(items, hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
  return items;
}

HomeMenuAction homeActionForInitialMenuItem(HomeMenuItem item) {
  switch (item) {
    case HomeMenuItem::FILE_BROWSER:
      return HomeMenuAction::BrowseFiles;
    case HomeMenuItem::LIBRARY:
      return HomeMenuAction::Library;
    case HomeMenuItem::PLUGINS:
      return HomeMenuAction::Plugins;
    case HomeMenuItem::FILE_TRANSFER:
      return HomeMenuAction::FileTransfer;
    case HomeMenuItem::SETTINGS_MENU:
      return HomeMenuAction::Settings;
    case HomeMenuItem::NONE:
    default:
      return HomeMenuAction::ContinueReading;
  }
}

int findMenuActionIndex(const HomeMenuEntries& items, HomeMenuAction action) {
  for (int i = 0; i < items.size(); ++i) {
    if (items[i].action == action) {
      return i;
    }
  }
  return -1;
}

bool isMinimalTheme() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::MINIMAL;
}

bool isDashboardTheme() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::DASHBOARD;
}

bool isLyraExtendedTheme() {
  return static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_3_COVERS;
}

bool usesMinimalHomeInteraction() { return isMinimalTheme() || isDashboardTheme(); }

bool showMinimalHomeButtonHints(const MappedInputManager& mappedInput) { return !mappedInput.hasTouch(); }

bool isAnyFrontButtonPressed(const MappedInputManager& mappedInput) {
  return mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK) ||
         mappedInput.isFrontButtonPressed(HalGPIO::BTN_CONFIRM) ||
         mappedInput.isFrontButtonPressed(HalGPIO::BTN_LEFT) || mappedInput.isFrontButtonPressed(HalGPIO::BTN_RIGHT);
}

int minimalHomeNavCount(const bool hasCurrentBook) { return hasCurrentBook ? 4 : 3; }

int minimalHomeCoverWidth(int coverHeight) {
  (void)coverHeight;
  return MinimalMetrics::homeCoverImageWidth;
}

int minimalHomeCoverHeight(int coverHeight) {
  (void)coverHeight;
  return MinimalMetrics::homeCoverImageHeight;
}

std::string minimalHomeCoverPath(const RecentBook& book, int coverHeight) {
  if (book.coverBmpPath.empty()) {
    return {};
  }
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crossdink")
        .getAdaptiveThumbBmpPath(minimalHomeCoverWidth(coverHeight), minimalHomeCoverHeight(coverHeight));
  }
  return UITheme::getCoverThumbPath(book.coverBmpPath, minimalHomeCoverWidth(coverHeight),
                                    minimalHomeCoverHeight(coverHeight));
}

int dashboardHomeCoverWidth(int coverHeight) {
  (void)coverHeight;
  return DashboardMetrics::homeCoverImageWidth;
}

int dashboardHomeCoverHeight(int coverHeight) {
  (void)coverHeight;
  return DashboardMetrics::homeCoverImageHeight;
}

std::string dashboardHomeCoverPath(const RecentBook& book, int coverHeight) {
  if (book.coverBmpPath.empty()) {
    return {};
  }
  if (FsHelpers::hasEpubExtension(book.path)) {
    return Epub(book.path, "/.crossdink")
        .getAdaptiveThumbBmpPath(dashboardHomeCoverWidth(coverHeight), dashboardHomeCoverHeight(coverHeight));
  }
  return UITheme::getCoverThumbPath(book.coverBmpPath, dashboardHomeCoverWidth(coverHeight),
                                    dashboardHomeCoverHeight(coverHeight));
}

void appendCarouselCoverStateToKey(std::string& key, const RecentBook& book) {
  key += book.path;
  key += '\0';
  key += book.title;
  key += '\0';
  key += book.coverBmpPath;
  key += '\0';

  if (book.coverBmpPath.empty()) {
    key += "0:0";
    key += '\0';
    return;
  }

  const std::string centerPath =
      UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kCenterThumbW, LyraCarouselTheme::kCenterThumbH);
  const std::string sidePath =
      UITheme::getCoverThumbPath(book.coverBmpPath, LyraCarouselTheme::kSideCoverW, LyraCarouselTheme::kSideCoverH);
  key += Storage.exists(centerPath.c_str()) ? '1' : '0';
  key += ':';
  key += Storage.exists(sidePath.c_str()) ? '1' : '0';
  key += '\0';
}

void buildCarouselCacheKey(const std::vector<RecentBook>& recentBooks, const GfxRenderer& renderer, std::string& key,
                           uint64_t& keyHash) {
  key.clear();
  key.reserve(512);
  // The family's name only: whether its files are open depends on what was drawn
  // so far, and reading them here would load the font on every Home.
  // shortcut: a replaced font under the same name shows in cached titles once
  // the recent books change; add the file size if that matters.
  key += SETTINGS.filenameFallbackFont;
  key += '\0';
  // Artwork includes Dark Mode's image-polarity correction. Progress, stats,
  // headers and menus are drawn live, so reading cannot invalidate this cache.
  key += SETTINGS.screenInverted ? "dark:1" : "dark:0";
  // Artwork positions follow the global header's reserved space.
  if (SETTINGS.displayStatusBarTextSize != 0) {
    key += "status-size:";
    key += static_cast<char>('0' + SETTINGS.displayStatusBarTextSize);
  }
  key += "safe-home:3";  // :3 = full-width Home body, artwork centered between status bar and menu
  key += static_cast<char>('0' + renderer.getOrientation());
  for (const auto edge : renderer.getViewableInsets().edges) key += static_cast<char>(edge);
  key += '\0';
  // A theme pack can change the carousel layout.
  key.append(SETTINGS.uiThemePack, strnlen(SETTINGS.uiThemePack, sizeof(SETTINGS.uiThemePack)));
  key += '\0';
  for (const auto& book : recentBooks) {
    appendCarouselCoverStateToKey(key, book);
  }
  keyHash = fnvHash64(key);
}

std::string carouselCachePath(int bookIdx) {
  char path[64];
  snprintf(path, sizeof(path), "/.crossdink/home_carousel_cache_%d.bin", bookIdx);
  return path;
}

void invalidateCarouselDiskCache() {
  for (int i = 0; i < HomeActivity::kMaxCachedBooks; ++i) {
    const std::string path = carouselCachePath(i);
    if (Storage.exists(path.c_str())) Storage.remove(path.c_str());
  }
  if (Storage.exists(LEGACY_CAROUSEL_CACHE_PATH)) Storage.remove(LEGACY_CAROUSEL_CACHE_PATH);
  if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) Storage.remove(CAROUSEL_CACHE_TMP_PATH);
}

bool isCarouselCacheHeaderValid(const CarouselCacheHeader& header, uint64_t cacheKeyHash, int bookCount,
                                const GfxRenderer& renderer) {
  return header.magic == CAROUSEL_CACHE_MAGIC && header.version == CAROUSEL_CACHE_VERSION &&
         header.keyHash == cacheKeyHash && header.frameCount == bookCount &&
         header.frameBufferSize == renderer.getBufferSize() && header.screenWidth == renderer.getScreenWidth() &&
         header.screenHeight == renderer.getScreenHeight() && header.centerCoverW == LyraCarouselTheme::kCenterThumbW &&
         header.centerCoverH == LyraCarouselTheme::kCenterThumbH &&
         header.sideCoverW == LyraCarouselTheme::kSideCoverW && header.sideCoverH == LyraCarouselTheme::kSideCoverH;
}

bool readCarouselCacheHeader(FsFile& file, CarouselCacheHeader& header) {
  CarouselCacheHeader readHeader{};
  if (!serialization::tryReadPod(file, readHeader)) {
    return false;
  }
  header = readHeader;
  return true;
}

bool hasValidCarouselDiskCache(const std::vector<RecentBook>& recentBooks, const GfxRenderer& renderer, int bookIdx) {
  const int bookCount = static_cast<int>(recentBooks.size());
  if (bookIdx < 0 || bookIdx >= bookCount) return false;

  std::string cacheKey;
  uint64_t cacheKeyHash = 0;
  buildCarouselCacheKey(recentBooks, renderer, cacheKey, cacheKeyHash);

  FsFile cacheFile;
  if (!Storage.openFileForRead("HOME", carouselCachePath(bookIdx), cacheFile)) {
    return false;
  }

  CarouselCacheHeader header{};
  const bool readOk = readCarouselCacheHeader(cacheFile, header);
  cacheFile.close();
  return readOk && isCarouselCacheHeaderValid(header, cacheKeyHash, bookCount, renderer);
}

int getVisibleRecentBookCount(const std::vector<RecentBook>& recentBooks) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return std::min(static_cast<int>(recentBooks.size()), metrics.homeRecentBooksCount);
}

int getHomeMenuSelectionOffset(const std::vector<RecentBook>& recentBooks) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  return metrics.homeContinueReadingInMenu ? 0 : getVisibleRecentBookCount(recentBooks);
}

}  // namespace

// ---------------------------------------------------------------------------
// Static carousel frame cache — survives HomeActivity re-creation so that
// returning to home (e.g. after settings) doesn't re-read covers from SD.
// Freed explicitly in openBook() before entering the reader.
// ---------------------------------------------------------------------------
namespace {
class CarouselCache {
 public:
  // One frame is 48 KB on current panels. Keep it out of the C3's constrained
  // internal heap whenever PSRAM is available; the owning buffers are static
  // because this cache deliberately survives HomeActivity recreation.
  HeapByteBuffer frameStorage[HomeActivity::kCarouselFrameCount];
  uint8_t* frames[HomeActivity::kCarouselFrameCount] = {};
  int frameBookIdx[HomeActivity::kCarouselFrameCount] = {-1};
  int frameCount = 0;
  int lastCenterIdx = -1;
  // Rendered by preRenderCarouselFrames() but not yet on SD; render() saves it after the refresh starts.
  int unsavedBookIdx = -1;
  std::string key;
  uint64_t keyHash = 0;

  int findFrameSlot(int bookIdx) const {
    for (int i = 0; i < HomeActivity::kCarouselFrameCount; ++i) {
      if (frameBookIdx[i] == bookIdx && frames[i] != nullptr) return i;
    }
    return -1;
  }

  void invalidate() {
    for (int i = 0; i < HomeActivity::kCarouselFrameCount; ++i) {
      frameStorage[i].reset();
      frames[i] = nullptr;
      frameBookIdx[i] = -1;
    }
    frameCount = 0;
    lastCenterIdx = -1;
    unsavedBookIdx = -1;
    key.clear();
    keyHash = 0;
  }
};

CarouselCache gCarouselCache;
}  // namespace

static_assert(HomeActivity::kMaxCachedBooks >= LyraCarouselMetrics::values.homeRecentBooksCount,
              "kMaxCachedBooks must cover all carousel slots");

int HomeActivity::getMenuItemCount() const {
  if (coverGridUi) return static_cast<int>(recentBooks.size()) + (4 + hasPlugins);
  const auto& metrics = UITheme::getInstance().getMetrics();
  int count = 4;  // File Browser, Library, File transfer, Settings
#if CROSSDINK_GOODIES
  count++;
#endif
  if (!metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    count += getVisibleRecentBookCount();
  } else if (metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    count++;  // Continue Reading menu item
  }
  if (hasPlugins) count++;
  if (hasReadingStats) {
    count++;
  }
  if (hasBookmarks || hasClippings) {
    count++;
  }
  return count;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(coverGridUi ? maxBooks : std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& storedBook : books) {
    // Limit to maximum number of recent books
    if (recentBooks.size() >= maxBooks) {
      break;
    }

    if (coverGridUi && library::isRootClippingsExport(storedBook.path)) {
      continue;
    }

    // Keep the first available file as Continue Reading, even when it is an export.
    if (!recentBooks.empty() && (library::isRootGeneratedLibraryFile(storedBook.path) ||
                                 library::isLibraryResourceDirectory(storedBook.path))) {
      continue;
    }
    RecentBook book = storedBook;
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }

    ensureReusableCoverPath(book);
    recentBooks.push_back(book);
  }
}

void HomeActivity::fillCoverGridFromLibrary() {
  if (recentBooks.size() >= CoverGridHomeUi::MAX_BOOKS) return;

  struct LibraryReader {
    library::LibraryIndexFile index;
    library::ClixRecord record;
  };
  auto reader = makeUniqueNoThrow<LibraryReader>();
  if (!reader) {
    LOG_ERR("HOME", "Cannot allocate library index reader for cover grid");
    return;
  }
  auto& index = reader->index;
  const bool indexOpen = index.open(library::libraryIndexPath());
  // An existing index paints now; the background build (LibraryPrewarm)
  // reconciles card changes, and the next Home entry shows them. Scanning here
  // on every boot and wake held the first paint behind a popup.
  const bool needsRefresh =
      !indexOpen || index.header().metadataEnabled != static_cast<uint8_t>(SETTINGS.libraryUseMetadata != 0);
  if (needsRefresh) {
    index.close();
    // Home has not painted yet. Give the same visible scan feedback as Library
    // before rebuilding an index for a large SD card.
    {
      RenderLock lock;
      renderer.clearScreen();
      GUI.drawPopup(renderer, tr(STR_LIBRARY_SCANNING));
      renderer.displayBuffer(initialRefreshMode);
      initialRefreshMode = HalDisplay::FAST_REFRESH;
    }
    library::BuildStats stats;
    const uint32_t generation = Storage.libraryContentGeneration();
    if (!library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0) ||
        !index.open(library::libraryIndexPath())) {
      LOG_ERR("HOME", "Cannot populate cover grid from library index");
      return;
    }
    // Same rule as the Library: a full, undegraded scan is current, so the
    // background build does not walk the card a second time.
    if (!stats.ranksDegraded && !stats.dedupDegraded && !stats.arrivalDegraded) Storage.noteLibraryScanned(generation);
  }

  for (uint16_t row = 0; row < index.bookCount() && recentBooks.size() < CoverGridHomeUi::MAX_BOOKS; ++row) {
    RecentBook book;
    const uint16_t ordinal = index.ordinalForRow(library::SortOrder::RecentDesc, row);
    if (ordinal == 0xffff || !index.readRecord(ordinal, reader->record) || !index.readPath(reader->record, book.path)) {
      continue;
    }
    if (std::any_of(recentBooks.begin(), recentBooks.end(),
                    [&book](const RecentBook& existing) { return existing.path == book.path; }) ||
        RecentBooksStore::isMissing(book)) {
      continue;
    }
    if (!index.readDisplayText(reader->record, book.title, book.author)) continue;
    recentBooks.push_back(std::move(book));
  }
}

HomeCoverSlots* HomeActivity::coverSlots() const {
  return packHomeUi ? &packHomeUi->covers() : coverGridUi ? &coverGridUi->covers() : nullptr;
}

bool HomeActivity::loadCoverGridThumbnails() {
  HomeCoverSlots& slots = *coverSlots();
  // Zero (no reader-made thumb) when a pack Home shows no covers.
  HomeCoverThumbs::coverGridThumbHeight = packHomeUi && packHomeUi->bookCount() == 0 ? 0 : slots.heightFor(0);
  // A pack Home keeps one book for Continue and Back even with no covers block; it shows only bookCount().
  const size_t shown =
      packHomeUi ? std::min(recentBooks.size(), static_cast<size_t>(packHomeUi->bookCount())) : recentBooks.size();
  bool pathsChanged = false;
  std::vector<CoverJob> jobs;
  jobs.reserve(shown);
  for (size_t i = 0; i < shown; ++i) {
    auto& book = recentBooks[i];
    if (book.coverState == RecentBook::CoverState::Missing || !Storage.exists(book.path.c_str())) continue;
    if (book.coverBmpPath.empty()) {
      if (FsHelpers::hasEpubExtension(book.path)) {
        auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crossdink");
        if (epub) book.coverBmpPath = epub->getThumbBmpPath();
      } else if (FsHelpers::hasXtcExtension(book.path)) {
        auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crossdink");
        if (xtc) book.coverBmpPath = xtc->getThumbBmpPath();
      }
      pathsChanged = pathsChanged || !book.coverBmpPath.empty();
    }
    queueMissingThumbs(jobs, i, HomeCoverThumbs::forCoverGrid(book.path, slots.widthFor(i), slots.heightFor(i)));
  }
  startCoverWorker(std::move(jobs));
  return pathsChanged;
}

void HomeActivity::loadAllBookStats() {
  const auto start = millis();
  const int count = std::min(static_cast<int>(recentBooks.size()), kMaxCachedBooks);
  for (int i = 0; i < count; ++i) {
    const std::string cachePath = getRecentBookCachePath(recentBooks[i]);
    cachedBookStats[i] = loadRecentBookStats(recentBooks[i], cachePath);
    cachedBookProgress[i] = loadRecentBookProgress(recentBooks[i], cachePath, &cachedBookSyncMarks[i]);
  }
  bookStatsCached = true;
  LOG_DBG("HOME", "carousel: cached stats/progress for %d book(s) in %lums", count, millis() - start);
}

void HomeActivity::loadRecentCovers(int coverHeight) {
  std::vector<CoverJob> jobs;
  jobs.reserve(recentBooks.size());
  for (size_t bookIdx = 0; bookIdx < recentBooks.size(); ++bookIdx) {
    RecentBook& book = recentBooks[bookIdx];
    if (!Storage.exists(book.path.c_str())) continue;
    ensureReusableCoverPath(book);
    if (book.coverBmpPath.empty()) continue;
    queueMissingThumbs(jobs, bookIdx, HomeCoverThumbs::forActiveTheme(book.path, coverHeight));
  }
  startCoverWorker(std::move(jobs));
}

void HomeActivity::queueMissingThumbs(std::vector<CoverJob>& jobs, const size_t bookIdx,
                                      const HomeCoverThumbs::Specs& specs) {
  const RecentBook& book = recentBooks[bookIdx];
  CoverJob job;
  for (uint8_t i = 0; i < specs.count; ++i) {
    const HomeCoverThumbs::Spec& spec = specs.items[i];
    const std::string thumbPath = HomeCoverThumbs::path(book.path, book.coverBmpPath, spec);
    if (!thumbPath.empty() && Storage.exists(thumbPath.c_str())) {
      if (spec.kind != HomeCoverThumbs::Spec::Kind::CoverGrid) continue;
      // Grid thumbs must match the slot exactly; an older thumb under the same
      // name is regenerated.
      FsFile thumbFile;
      if (Storage.openFileForRead("HOME", thumbPath, thumbFile)) {
        Bitmap thumb(thumbFile);
        const bool matches = thumb.parseHeaders() == BmpReaderError::Ok && thumb.getWidth() == spec.width &&
                             thumb.getHeight() == spec.height;
        thumbFile.close();
        if (matches) continue;
      }
    }
    job.specs.items[job.specs.count++] = spec;
  }
  if (job.specs.count == 0) return;
  job.path = book.path;
  job.bookIdx = bookIdx;
  jobs.push_back(std::move(job));
}

// Render task, RenderLock held.
void HomeActivity::startCoverWorker(std::vector<CoverJob>&& jobs) {
  recentsLoading = true;
  coverWorker.jobs = std::move(jobs);
  if (coverWorker.jobs.empty()) {
    applyCoverJobs();
    return;
  }
  // Thumbnail generation may need a 32 KB contiguous inflate buffer. The Home
  // cover snapshot is only a redraw cache, so release it before ZIP work.
  if (coverBuffer) {
    freeCoverBuffer();
    coverRendered = false;
  }
  // The covers are made on the worker core while Home stays drawn and takes
  // input; the render after the job draws them. Decoder buffers go to PSRAM.
  // 4.8 KB used on device (0929e log). The stack goes to PSRAM too (SD only,
  // no flash) so its self-delete leaves no internal hole (PsramWorker.h).
  constexpr uint32_t STACK_BYTES = 8192;
  if (!coverWorker.done) coverWorker.done = xSemaphoreCreateBinary();
  coverWorker.cancel.store(false, std::memory_order_relaxed);
  coverWorker.finished.store(false, std::memory_order_relaxed);
  powerManager.beginBackgroundWork();
  if (coverWorker.done) {
    // Set before the task can run: coverWorkerMain() reads it to decide how to exit.
    coverWorker.psramStack = true;
    if (psramworker::start(coverWorkerMain, "HomeCovers", STACK_BYTES, this, &coverWorker.task, TaskCores::kWorker)) {
      return;
    }
    LOG_DBG("HOME", "HomeCovers: no PSRAM stack, using internal RAM");
    coverWorker.psramStack = false;
    if (xTaskCreatePinnedToCore(coverWorkerMain, "HomeCovers", STACK_BYTES, this, 1, &coverWorker.task,
                                TaskCores::kWorker) == pdPASS) {
      return;
    }
  }
  coverWorker.task = nullptr;
  powerManager.endBackgroundWork();
  LOG_ERR("HOME", "Cannot start cover worker; making covers on the render task");
  runCoverJobs();
  applyCoverJobs();
  requestUpdate();  // draw them, as the worker's completion would
}

void HomeActivity::coverWorkerMain(void* param) {
  auto* self = static_cast<HomeActivity*>(param);
  self->runCoverJobs();
  self->coverWorker.finished.store(true, std::memory_order_release);
  powerManager.endBackgroundWork();
  activityManager.requestUpdate(true);
  PerfLog::noteTaskExit("HomeCovers");
  const bool parks = self->coverWorker.psramStack;
  // The activity may be destroyed as soon as this is given (after reaping a parked task).
  xSemaphoreGive(self->coverWorker.done);
  if (parks) psramworker::park();
  vTaskDelete(nullptr);
}

// Worker task (or the render task as a fallback). Touches only coverWorker.jobs.
void HomeActivity::runCoverJobs() {
  const unsigned long start = millis();
  // Lets joinCoverWorker(true) stop a thumbnail mid-decode; the .tmp file is removed and redone next visit.
  JpegToBmpConverter::setCancelFlag(&coverWorker.cancel);
  PngToBmpConverter::setCancelFlag(&coverWorker.cancel);
  for (auto& job : coverWorker.jobs) {
    if (coverWorker.cancel.load(std::memory_order_relaxed)) break;
    bool generated = true;
    if (FsHelpers::hasEpubExtension(job.path)) {
      Epub epub(job.path, "/.crossdink");
      bool needsMetadata = false;
      for (uint8_t i = 0; i < job.specs.count; ++i) {
        needsMetadata |= job.specs.items[i].kind != HomeCoverThumbs::Spec::Kind::CoverGrid;
      }
      if (needsMetadata && !epub.load(true, true, Epub::XLocationLoadMode::Skip)) {
        LOG_ERR("HOME", "failed to load EPUB cache for thumb generation: %s", job.path.c_str());
        continue;
      }
      for (uint8_t i = 0; i < job.specs.count; ++i) {
        generated = HomeCoverThumbs::generate(epub, job.specs.items[i]) && generated;
      }
      job.coverMissing = !generated && needsMetadata && !epub.hasCoverImage();
    } else {
      Xtc xtc(job.path, "/.crossdink");
      if (!xtc.load()) continue;
      for (uint8_t i = 0; i < job.specs.count; ++i) {
        generated = HomeCoverThumbs::generate(xtc, job.specs.items[i]) && generated;
      }
    }
    job.generated = generated;
  }
  JpegToBmpConverter::setCancelFlag(nullptr);
  PngToBmpConverter::setCancelFlag(nullptr);
  LOG_DBG("HOME", "cover worker: %u book(s) in %lums on core %d, stack left %u",
          static_cast<unsigned>(coverWorker.jobs.size()), millis() - start, xPortGetCoreID(),
          static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
}

// Render task, RenderLock held.
void HomeActivity::joinCoverWorker(const bool cancel) {
  if (!coverWorker.task) return;
  if (cancel) coverWorker.cancel.store(true, std::memory_order_relaxed);
  // Bounded by one decoded row (or the current cover copy/load) once cancelled; the worker never takes RenderLock.
  xSemaphoreTake(coverWorker.done, portMAX_DELAY);
  if (coverWorker.psramStack) psramworker::reap(coverWorker.task);
  coverWorker.task = nullptr;
  coverWorker.finished.store(false, std::memory_order_relaxed);
}

// Render task, RenderLock held, worker joined.
void HomeActivity::applyCoverJobs() {
  // Home only loads kMaxCachedBooks recents; fixed storage avoids an aborting std::vector allocation on low heap.
  std::array<char, kMaxCachedBooks> bookUpdated{};
  for (const auto& job : coverWorker.jobs) {
    if (job.bookIdx >= recentBooks.size() || recentBooks[job.bookIdx].path != job.path) continue;
    if (job.coverMissing) {
      markCoverMissing(recentBooks[job.bookIdx]);
    } else if (job.generated && job.bookIdx < bookUpdated.size()) {
      bookUpdated[job.bookIdx] = true;
    }
  }
  const bool anyJobs = !coverWorker.jobs.empty();
  std::vector<CoverJob>().swap(coverWorker.jobs);
  if (anyJobs) coverRendered = false;
  recentsLoading = false;
  recentsLoaded = !std::exchange(coverReloadPending, false);
  if (HomeCoverSlots* slots = coverSlots()) {
    // Without jobs every thumb was there when the frame was drawn: keep its snapshots for the next draw.
    if (anyJobs) slots->refreshPaths();
    return;
  }

  const bool isCarouselTheme =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  if (isCarouselTheme && std::any_of(bookUpdated.begin(), bookUpdated.end(), [](char updated) { return updated; })) {
    // A changed cover affects the centre and side artwork in every position.
    // Rebuild only the viewed position; other positions remain lazy.
    invalidateCarouselDiskCache();
    freeCarouselFrames();
    gCarouselCache.invalidate();
    preRenderCarouselFrames();
    requestUpdate();
  }
}

void HomeActivity::onEnter() {
  {
    RenderLock lock(*this);
    filenameFontSystem.refreshIfLoaded(renderer);
  }

  Activity::onEnter();

  hasPlugins = SETTINGS.pluginsEnabled != 0;
  if (const ThemePackHome::Layout* layout = ThemePack::homeLayout()) {
    packHomeUi = makeUniqueNoThrow<PackHomeUi>(renderer, *layout);
    if (!packHomeUi) LOG_ERR("HOME", "Cannot allocate theme pack Home; using the base theme's");
  }
  if (!packHomeUi && UITheme::hasCoverGridHome()) {
    coverGridUi = makeUniqueNoThrow<CoverGridHomeUi>(renderer);
    if (!coverGridUi) LOG_ERR("HOME", "Cannot allocate cover grid UI; using standard Home");
  }
  // A pack Home replaces the base theme's Home, carousel included.
  const bool isCarouselTheme = !packHomeUi && static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) ==
                                                  CrossPointSettings::UI_THEME::LYRA_CAROUSEL;

  // Check if any books have bookmarks (directory scan only, no file parsing).
  // Cover Grid has no Saved entry, and a pack Home only when its layout does.
  if (packHomeUi ? packHomeUi->mayOpen(ThemePackHome::Action::Saved) : !coverGridUi) {
    hasBookmarks = BookmarkStore::hasAnyBookmarks();
    hasClippings = ClippingStore::hasAnyClippings();
  }

  selectorIndex = 0;
  lastCarouselBookIndex = 0;
  carouselCoverTouchDownIndex = -1;
  carouselCoverTouchDownWasSelected = false;
  carouselMenuTouchDownIndex = -1;
  minimalMenuOpen = false;
  minimalSuppressInitialFrontRelease = usesMinimalHomeInteraction();
  backPressSeen = false;
  minimalMenuIndex = 0;
  minimalHomeNavIndex = -1;
  carouselFramesReady = false;
  carouselWarmupPending = isCarouselTheme;
  inputSinceEnter = false;
  enteredAtMs = millis();
  bootWorkSettled.store(false, std::memory_order_relaxed);
  libraryPrewarmHandOff = false;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int recentBooksToLoad =
      packHomeUi    ? std::max(1, packHomeUi->bookCount())
      : coverGridUi ? CoverGridHomeUi::MAX_BOOKS
                    : std::min(kMaxCachedBooks, std::max(metrics.homeRecentBooksCount, HOME_BOOK_SWAP_RECENT_COUNT));
  RECENT_BOOKS.ensureLoaded();
  loadRecentBooks(recentBooksToLoad);
  gridHasContinueReading = !recentBooks.empty();
  if (coverGridUi) fillCoverGridFromLibrary();

  const auto selectInitialBook = [this, &metrics](const std::string& path) {
    if (path.empty()) {
      return false;
    }

    for (int i = 0; i < static_cast<int>(recentBooks.size()); ++i) {
      if (recentBooks[i].path == path) {
        if (metrics.homeRecentBooksCount == 1 && i > 0 && !coverGridUi && !packHomeUi) {
          std::rotate(recentBooks.begin(), recentBooks.begin() + i, recentBooks.end());
          selectorIndex = 0;
          lastCarouselBookIndex = 0;
        } else {
          selectorIndex = i;
          lastCarouselBookIndex = i;
        }
        return true;
      }
    }
    return false;
  };

  if (!selectInitialBook(initialBookPath)) {
    selectInitialBook(APP_STATE.openEpubPath);
  }
  kosync_auto::retryUnsynced(APP_STATE.openEpubPath);

  reloadGlobalStats();
  if (isCarouselTheme) {
    loadAllBookStats();
  } else if (isLyraExtendedTheme() && !packHomeUi) {
    // Every tile shows its % and KOSync badge: one small read per book, here instead of per draw.
    for (int i = 0; i < std::min(static_cast<int>(recentBooks.size()), kMaxCachedBooks); ++i) {
      cachedBookProgress[i] = loadRecentBookProgress(recentBooks[i], &cachedBookSyncMarks[i]);
    }
  }
  if (packHomeUi) beginPackHome();
  updateHighlightedBookContext();

  if (coverGridUi) {
    const int base = static_cast<int>(recentBooks.size());
    switch (initialMenuItem) {
      case HomeMenuItem::FILE_BROWSER:
        selectorIndex = base;
        break;
      case HomeMenuItem::LIBRARY:
        selectorIndex = base + 1;
        break;
      case HomeMenuItem::PLUGINS:
        selectorIndex = base + 2;
        break;
      case HomeMenuItem::FILE_TRANSFER:
        selectorIndex = base + 2 + hasPlugins;
        break;
      case HomeMenuItem::SETTINGS_MENU:
        selectorIndex = base + 3 + hasPlugins;
        break;
      case HomeMenuItem::NONE:
        break;
    }
    // The featured book's badge ignores the selection: keep its % and mark.
    if (!recentBooks.empty() && (gridHasContinueReading || KOREADER_STORE.hasCredentials())) {
      cachedBookProgress[0] = loadRecentBookProgress(recentBooks[0], &cachedBookSyncMarks[0]);
    }
    coverGridUi->begin(recentBooks, hasPlugins, gridHasContinueReading,
                       gridHasContinueReading ? cachedBookProgress[0] : -1.0f);
  } else if (!packHomeUi && initialMenuItem != HomeMenuItem::NONE) {
    const bool includeContinueReading = metrics.homeContinueReadingInMenu && !recentBooks.empty();
    const auto menuItems =
        buildSelectableHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings, includeContinueReading);
    const int menuIndex = findMenuActionIndex(menuItems, homeActionForInitialMenuItem(initialMenuItem));
    if (menuIndex >= 0) {
      selectorIndex = getHomeMenuSelectionOffset(recentBooks) + menuIndex;
    }
  }

  if (usesMinimalHomeInteraction() && initialMenuItem == HomeMenuItem::PLUGINS && hasPlugins) {
    minimalMenuOpen = true;
    const auto menuItems = buildMinimalMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
    minimalMenuIndex = findMenuActionIndex(menuItems, HomeMenuAction::Plugins);
  }

  if (isCarouselTheme && hasValidCarouselDiskCache(recentBooks, renderer, getHighlightedBookIndex())) {
    preRenderCarouselFrames();
  }

  requestUpdate();
}

RecentBookProgress::SyncBadge HomeActivity::syncBadgeFor(const int idx) const {
  if (idx < 0 || idx >= static_cast<int>(recentBooks.size())) return RecentBookProgress::SyncBadge::None;
  if (!coverGridUi && !packHomeUi && idx == getHighlightedBookIndex()) {
    return homeSyncBadge(recentBooks[idx], currentBookProgressPercent, currentBookSyncMark);
  }
  // Cover Grid's featured book, a pack Home's books and Lyra Extended's others: loaded in onEnter().
  if (idx >= kMaxCachedBooks) return RecentBookProgress::SyncBadge::None;
  return homeSyncBadge(recentBooks[idx], cachedBookProgress[idx], cachedBookSyncMarks[idx]);
}

void HomeActivity::beginSyncBadge() {
  // Cover Grid and a pack Home: the badge is always the most recent book's, whatever is selected.
  syncBadgeBook = coverGridUi || packHomeUi ? 0 : getHighlightedBookIndex();
  syncBadgeShown = syncBadgeFor(syncBadgeBook);
  if (isLyraExtendedTheme() && !packHomeUi) {
    for (int i = 0; i < KOSyncBadge::HOME_SLOTS; ++i) KOSyncBadge::setHomeState(syncBadgeFor(i), i);
  } else {
    KOSyncBadge::setHomeState(syncBadgeShown);
  }
}

void HomeActivity::endSyncBadge() {
  syncBadgeBox = KOSyncBadge::takeRect(isLyraExtendedTheme() && !packHomeUi ? syncBadgeBook : 0);
}

bool HomeActivity::repaintSyncBadge() {
  if (syncBadgeBox.width == 0) return false;
  const auto badge = syncBadgeFor(syncBadgeBook);
  if (badge == syncBadgeShown) return false;
  KOSyncBadge::repaint(renderer, syncBadgeBox, badge);
  syncBadgeShown = badge;
  return true;
}

int HomeActivity::getHighlightedBookIndex() const {
  if (recentBooks.empty()) {
    return -1;
  }

  if (coverGridUi) {
    return selectorIndex < static_cast<int>(recentBooks.size()) ? selectorIndex : 0;
  }
  // A pack Home's book stats and the Stats screen follow the most recent book: no card reads while moving.
  if (packHomeUi) return 0;

  const int visibleBookCount = getVisibleRecentBookCount();
  const int highlightedBookIdx = (selectorIndex < visibleBookCount) ? selectorIndex : lastCarouselBookIndex;
  return std::clamp(highlightedBookIdx, 0, visibleBookCount - 1);
}

int HomeActivity::getVisibleRecentBookCount() const {
  return coverGridUi || packHomeUi ? static_cast<int>(recentBooks.size()) : ::getVisibleRecentBookCount(recentBooks);
}

bool HomeActivity::canSwapHomeBook() const {
  return !coverGridUi && !packHomeUi && UITheme::getInstance().getMetrics().homeRecentBooksCount == 1 &&
         recentBooks.size() > 1;
}

void HomeActivity::showNextRecentBookOnHome() {
  if (!canSwapHomeBook()) {
    return;
  }

  std::rotate(recentBooks.begin(), recentBooks.begin() + 1, recentBooks.end());
  selectorIndex = 0;
  lastCarouselBookIndex = 0;
  bookStatsCached = false;
  updateHighlightedBookContext();
  invalidateCoverCache();
  requestUpdate();
}

std::string HomeActivity::getCurrentBookPath() const {
  const int idx = getHighlightedBookIndex();
  return idx >= 0 ? recentBooks[idx].path : std::string{};
}

std::string HomeActivity::getCurrentBookTitle() const {
  const int idx = getHighlightedBookIndex();
  return idx >= 0 ? recentBooks[idx].title : std::string{};
}

std::unique_ptr<Activity> HomeActivity::createFrontlightReadingStatsActivity() {
  const std::string path = APP_STATE.openEpubPath;
  const bool validEpub = FsHelpers::hasEpubExtension(path) && Storage.exists(path.c_str());
  std::string title = tr(STR_READING_STATS);
  float progress = -1.0f;
  if (validEpub) {
    const auto recent = std::find_if(recentBooks.begin(), recentBooks.end(),
                                     [&path](const RecentBook& book) { return book.path == path; });
    if (recent != recentBooks.end()) {
      title = recent->title;
      progress = RecentBookProgress::loadCachedEpubPercent(*recent);
    } else {
      const size_t slash = path.find_last_of('/');
      title = slash == std::string::npos ? path : path.substr(slash + 1);
    }
  }
  const std::string cachePath = validEpub ? Epub::cachePathForFilePath(path, "/.crossdink") : std::string{};
  const bool showBookStats = validEpub && BookStatsTracking::isEnabled(cachePath);
  const BookReadingStats bookStats = showBookStats ? BookReadingStats::load(cachePath) : BookReadingStats{};
  if (!SETTINGS.shouldTrackReadingStats()) return {};
  if (!showBookStats) {
    title = tr(STR_READING_STATS);
    progress = -1.0f;
  }
  const GlobalReadingStats deviceStats = GlobalReadingStats::load();
  const std::string statsCachePath = showBookStats ? cachePath : std::string{};
  auto activity =
      GlobalReadingStats::hasSyncedStats()
          ? makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, statsCachePath, bookStats, progress,
                                                 false, 0, deviceStats, GlobalReadingStats::loadAggregated(deviceStats))
          : makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, statsCachePath, bookStats, progress,
                                                 false, 0, deviceStats);
  if (activity && showBookStats) activity->setSyncBookPath(path);
  return activity;
}

void HomeActivity::onFrontlightPanelOpened() {
  frontlightPanelCovered = false;
  insetsBeforeFrontlightPanel = renderer.getViewableInsets();
  themeBeforeFrontlightPanel = SETTINGS.uiTheme;
  scaleBeforeFrontlightPanel = SETTINGS.uiScale;
  statusSizeBeforeFrontlightPanel = SETTINGS.displayStatusBarTextSize;
  memcpy(themePackBeforeFrontlightPanel, SETTINGS.uiThemePack, sizeof(themePackBeforeFrontlightPanel));
  // Save the selection before changed theme metrics can reinterpret its index.
  initialBookPath = getCurrentBookPath();
}

void HomeActivity::reloadGlobalStats() {
  if (coverGridUi) return;  // it draws no stats
  globalStats = GlobalReadingStats::load();
  syncedStatsPresent.reset();
  allDevicesStatsLoaded = false;
  // The menu reads the synced totals only when this device has none; otherwise Stats loads them when opened.
  if (!hasAnyGlobalStats(globalStats) && showAllDevicesStats()) ensureAllDevicesStats();
}

bool HomeActivity::showAllDevicesStats() {
  if (!syncedStatsPresent) syncedStatsPresent = GlobalReadingStats::hasSyncedStats();
  return *syncedStatsPresent;
}

const GlobalReadingStats& HomeActivity::ensureAllDevicesStats() {
  if (!std::exchange(allDevicesStatsLoaded, true)) {
    allDevicesGlobalStats = showAllDevicesStats() ? GlobalReadingStats::loadAggregated(globalStats) : globalStats;
  }
  return allDevicesGlobalStats;
}

void HomeActivity::onFrontlightPanelClosed() {
  if (themeBeforeFrontlightPanel != SETTINGS.uiTheme || scaleBeforeFrontlightPanel != SETTINGS.uiScale ||
      statusSizeBeforeFrontlightPanel != SETTINGS.displayStatusBarTextSize ||
      strncmp(themePackBeforeFrontlightPanel, SETTINGS.uiThemePack, sizeof(themePackBeforeFrontlightPanel)) != 0 ||
      insetsBeforeFrontlightPanel != renderer.getViewableInsets()) {
    // Drawer Settings keeps Home alive. Recreate its theme-specific controls,
    // cover snapshots and thumbnail loading state through the normal lifecycle.
    // ActivityManager owns the replacement; its heavy caches allocate onEnter,
    // after the outgoing Home has released its buffers in onExit.
    auto home = makeUniqueNoThrow<HomeActivity>(renderer, mappedInput, HomeMenuItem::NONE, HalDisplay::FAST_REFRESH,
                                                initialBookPath);
    if (home) {
      activityManager.replaceActivity(std::move(home));
      return;
    }
    LOG_ERR("HOME", "Cannot rebuild Home after layout change");
  }
  // Only the drawer's own screens (Stats, Settings) can change what Home shows.
  if (frontlightPanelCovered) {
    reloadGlobalStats();
    bookStatsCached = false;
    updateHighlightedBookContext();
  }
  requestUpdate();
}

bool HomeActivity::handleFrontlightPanelResult(const FrontlightPanelResult& result) {
  if (result.bookPath.empty() || result.action == FrontlightPanelAction::None) return false;
  if (result.action != FrontlightPanelAction::SyncProgress &&
      result.action != FrontlightPanelAction::NearbyPositionSync &&
      result.action != FrontlightPanelAction::SendNearbyBook) {
    return false;
  }

  PendingOverlayResume resume;
  resume.origin = PendingOverlayOrigin::Home;
  resume.overlay = PendingOverlayType::FrontlightDrawer;
  resume.selectedIndex = result.state.selectedAction;
  resume.bookPath = result.bookPath;
  resume.returnHomeAfterReaderFlow = result.action == FrontlightPanelAction::NearbyPositionSync;
  if (result.action == FrontlightPanelAction::SyncProgress) {
    if (KOREADER_STORE.hasCredentials()) APP_STATE.setPendingOverlayResume(resume);
    return startGlobalSyncProgress();
  }
  if (result.action == FrontlightPanelAction::NearbyPositionSync) {
    activityManager.goToReaderAndRunMenuAction(result.bookPath,
                                               static_cast<uint8_t>(EpubReaderMenuAction::NEARBY_POSITION_SYNC));
    APP_STATE.setPendingOverlayResume(std::move(resume));
    return true;
  }
  if (!activityManager.goToNearbyBookSend(result.bookPath, false)) return false;
  APP_STATE.setPendingOverlayResume(std::move(resume));
  return true;
}

void HomeActivity::updateHighlightedBookContext() {
  if (coverGridUi) return;  // it draws only the featured book's %, read in onEnter()
  currentBookStats = BookReadingStats{};
  currentBookProgressPercent = -1.0f;
  currentBookSyncMark = {};
  currentBookChapterTitle.clear();

  const int idx = getHighlightedBookIndex();
  const bool useCachedStats = idx >= 0 && bookStatsCached && idx < kMaxCachedBooks;
  if (idx >= 0) {
    const RecentBook& book = recentBooks[idx];
    const std::string cachePath = getRecentBookCachePath(book);
    const bool isEpub = FsHelpers::hasEpubExtension(book.path);
    const bool loadChapterTitle = isDashboardTheme() && !packHomeUi;
    if (useCachedStats) {
      currentBookStats = visibleRecentBookStats(cachePath, cachedBookStats[idx]);
      currentBookProgressPercent = cachedBookProgress[idx];
      currentBookSyncMark = cachedBookSyncMarks[idx];
      if (loadChapterTitle && isEpub) {
        currentBookChapterTitle = loadEpubHighlightedChapterTitle(cachePath, currentBookProgressPercent);
      }
    } else {
      currentBookStats = loadRecentBookStats(book, cachePath);
      currentBookProgressPercent = loadRecentBookProgress(book, cachePath, &currentBookSyncMark);
      if (loadChapterTitle && isEpub) {
        currentBookChapterTitle = loadEpubHighlightedChapterTitle(cachePath, currentBookProgressPercent);
      }
    }
  }

  hasReadingStats =
      SETTINGS.shouldTrackReadingStats() && (hasAnyBookStats(currentBookStats) || hasAnyGlobalStats(globalStats) ||
                                             (showAllDevicesStats() && hasAnyGlobalStats(allDevicesGlobalStats)));
}

void HomeActivity::onExit() {
  Activity::onExit();
  joinCoverWorker(/*cancel=*/true);
  std::vector<CoverJob>().swap(coverWorker.jobs);
  if (coverWorker.done) vSemaphoreDelete(coverWorker.done);
  coverWorker.done = nullptr;
  recentsLoading = false;
  coverReloadPending = false;
  // Opening the Library lets it finish the walk; anything else gets the card
  // and heap back before it starts.
  LibraryPrewarm::stop(libraryPrewarmHandOff);
  libraryPrewarmHandOff = false;

  coverGridUi.reset();
  packHomeUi.reset();
  carouselMenuTouchDownIndex = -1;
  freeCoverBuffer();
  gCarouselCache.invalidate();
  freeCarouselFrames();
  carouselWarmupPending = false;
}

bool HomeActivity::storeCoverBuffer() {
  // render() must have already set the cover rect; without it we'd be back to
  // cloning the whole framebuffer.
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  if (ESP.getFreeHeap() < needed || ESP.getMaxAllocHeap() < needed) {
    LOG_DBG("HOME", "Skipping cover buffer cache (%zu bytes, free=%" PRIu32 ", maxAlloc=%" PRIu32 ")", needed,
            ESP.getFreeHeap(), ESP.getMaxAllocHeap());
    return false;
  }
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  coverBufferInverted = SETTINGS.screenInverted != 0;
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::invalidateCoverCache() {
  coverRendered = false;
  freeCoverBuffer();
}

void HomeActivity::invalidatePolarityMismatchedCaches() {
  const bool darkModeEnabled = SETTINGS.screenInverted != 0;
  if (coverBufferStored && coverBufferInverted != darkModeEnabled) {
    invalidateCoverCache();
  }
  if (carouselFramesReady && carouselFramesInverted != darkModeEnabled) {
    freeCarouselFrames();
    gCarouselCache.invalidate();
    carouselWarmupPending = true;
  }
}

void HomeActivity::freeCarouselFrames() {
  // Instance pointers are aliases into the static cache — do not free here.
  for (int i = 0; i < kCarouselFrameCount; ++i) carouselFrames[i] = nullptr;
  carouselFramesReady = false;
}

bool HomeActivity::allocateCarouselFrameSlots(int targetFrameCount) {
  const size_t bufferSize = renderer.getBufferSize();
  const bool usePsram = psramHeapAvailable();
  int frameCount = 0;
  for (int attemptFrameCount = targetFrameCount; attemptFrameCount >= 1; --attemptFrameCount) {
    bool allocFailed = false;
    for (int i = 0; i < attemptFrameCount; ++i) {
      // This is a full framebuffer-sized cache, too large for stack/static
      // storage. PSRAM keeps the X4 Pro reader-exit path from fragmenting its
      // internal heap; C3 continues to use the guarded default heap path.
      auto frame = usePsram ? makePsramByteBufferNoThrow(bufferSize) : makeHeapByteBufferNoThrow(bufferSize);
      if (!frame) {
        LOG_ERR("HOME", "preRenderCarouselFrames: malloc failed for frame %d while allocating %d frame(s)", i,
                attemptFrameCount);
        allocFailed = true;
        break;
      }
      if (!usePsram && !hasHeapForCarouselFrameCache()) {
        LOG_INF("HOME",
                "carousel: low heap after frame cache alloc (%" PRIu32 " free, %" PRIu32 " maxAlloc); skipping cache",
                ESP.getFreeHeap(), ESP.getMaxAllocHeap());
        allocFailed = true;
        break;
      }
      gCarouselCache.frameStorage[i] = std::move(frame);
      gCarouselCache.frames[i] = gCarouselCache.frameStorage[i].get();
      gCarouselCache.frameBookIdx[i] = -1;
    }

    if (!allocFailed) {
      frameCount = attemptFrameCount;
      break;
    }

    for (int i = 0; i < attemptFrameCount; ++i) {
      gCarouselCache.frameStorage[i].reset();
      gCarouselCache.frames[i] = nullptr;
      gCarouselCache.frameBookIdx[i] = -1;
    }
  }

  if (frameCount == 0) {
    gCarouselCache.invalidate();
    return false;
  }

  gCarouselCache.frameCount = frameCount;
  LOG_INF("HOME", "carousel: frame cache capacity %d/%d (%s)", frameCount, targetFrameCount,
          usePsram ? "PSRAM" : "internal heap");
  return true;
}

void HomeActivity::renderCarouselFrameToCurrentBuffer(int bookIdx) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int homeTop = metrics.homeTopPadding + UITheme::getHeaderRect(renderer, 0).y - metrics.topPadding;
  bool coverRendered = false, coverBufferStored = false, bufferRestored = false;
  LyraCarouselTheme::setPreRenderIndex(bookIdx);
  renderer.clearScreen();
  // Snapshot the expensive artwork only. Fresh progress/stats and controls are
  // added after restoring it, without rereading or repainting the covers.
  GUI.drawRecentBookCover(renderer, Rect{0, homeTop, renderer.getScreenWidth(), metrics.homeCoverTileHeight},
                          recentBooks, static_cast<int>(recentBooks.size()), coverRendered, coverBufferStored,
                          bufferRestored, []() { return true; });
}

bool HomeActivity::saveCarouselFrameToDisk(uint64_t cacheKeyHash, int bookCount, int bookIdx, int slotIdx) {
  if (slotIdx < 0 || slotIdx >= kCarouselFrameCount || !carouselFrames[slotIdx] || bookIdx < 0 ||
      bookIdx >= bookCount) {
    return false;
  }
  const std::string cachePath = carouselCachePath(bookIdx);

  Storage.mkdir("/.crossdink");
  if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
  }

  FsFile file;
  if (!Storage.openFileForWrite("HOME", CAROUSEL_CACHE_TMP_PATH, file)) {
    return false;
  }

  const CarouselCacheHeader header = {
      CAROUSEL_CACHE_MAGIC,
      CAROUSEL_CACHE_VERSION,
      static_cast<uint16_t>(bookCount),
      static_cast<uint32_t>(renderer.getBufferSize()),
      cacheKeyHash,
      static_cast<uint16_t>(renderer.getScreenWidth()),
      static_cast<uint16_t>(renderer.getScreenHeight()),
      static_cast<uint16_t>(LyraCarouselTheme::kCenterThumbW),
      static_cast<uint16_t>(LyraCarouselTheme::kCenterThumbH),
      static_cast<uint16_t>(LyraCarouselTheme::kSideCoverW),
      static_cast<uint16_t>(LyraCarouselTheme::kSideCoverH),
  };
  if (!serialization::tryWritePod(file, header)) {
    file.close();
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to write SD cache header");
    return false;
  }

  const auto start = millis();
  // Save only the viewed position. Other positions are prepared when selected,
  // so entering Home never renders or writes the entire carousel in advance.
  const bool writeFailed = file.write(carouselFrames[slotIdx], renderer.getBufferSize()) != renderer.getBufferSize();

  const bool syncOk = file.sync();
  file.close();

  if (writeFailed || !syncOk) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to write SD cache snapshot");
    return false;
  }

  if (Storage.exists(cachePath.c_str())) {
    Storage.remove(cachePath.c_str());
  }
  if (!Storage.rename(CAROUSEL_CACHE_TMP_PATH, cachePath.c_str())) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
    LOG_ERR("HOME", "carousel: failed to promote SD cache snapshot");
    return false;
  }

  if (Storage.exists(LEGACY_CAROUSEL_CACHE_PATH)) Storage.remove(LEGACY_CAROUSEL_CACHE_PATH);
  LOG_DBG("HOME", "carousel: saved SD artwork for book %d in %lums", bookIdx, millis() - start);
  return true;
}

bool HomeActivity::loadCarouselFrameFromDisk(uint64_t cacheKeyHash, int bookCount, int bookIdx, int slotIdx) {
  if (slotIdx < 0 || slotIdx >= kCarouselFrameCount || !gCarouselCache.frames[slotIdx] || bookIdx < 0 ||
      bookIdx >= bookCount) {
    return false;
  }

  FsFile file;
  if (!Storage.openFileForRead("HOME", carouselCachePath(bookIdx), file)) {
    return false;
  }

  CarouselCacheHeader header{};
  if (!readCarouselCacheHeader(file, header) ||
      !isCarouselCacheHeaderValid(header, cacheKeyHash, bookCount, renderer)) {
    file.close();
    return false;
  }

  const size_t expectedBytes = renderer.getBufferSize();
  size_t totalBytesRead = 0;
  while (totalBytesRead < expectedBytes) {
    const int bytesRead = file.read(gCarouselCache.frames[slotIdx] + totalBytesRead, expectedBytes - totalBytesRead);
    if (bytesRead <= 0) {
      break;
    }
    totalBytesRead += static_cast<size_t>(bytesRead);
  }
  file.close();
  if (totalBytesRead != expectedBytes) {
    LOG_ERR("HOME", "carousel: short read for slot %d (%zu/%zu bytes)", slotIdx, totalBytesRead, expectedBytes);
    return false;
  }

  gCarouselCache.frameBookIdx[slotIdx] = bookIdx;
  carouselFrames[slotIdx] = gCarouselCache.frames[slotIdx];
  return true;
}

int HomeActivity::chooseCarouselEvictionSlot(int centerIdx, int bookCount, std::optional<int> protectedBookIdx) const {
  for (int i = 0; i < kCarouselFrameCount; ++i) {
    if (gCarouselCache.frames[i] && gCarouselCache.frameBookIdx[i] < 0) {
      return i;
    }
  }

  int evictSlot = -1;
  int maxDist = -1;
  for (int i = 0; i < kCarouselFrameCount; ++i) {
    if (!gCarouselCache.frames[i]) continue;
    const int cachedBookIdx = gCarouselCache.frameBookIdx[i];
    if (protectedBookIdx.has_value() && cachedBookIdx == protectedBookIdx.value()) continue;
    const int diff = std::abs(cachedBookIdx - centerIdx);
    const int dist = std::min(diff, bookCount - diff);
    if (dist > maxDist) {
      maxDist = dist;
      evictSlot = i;
    }
  }
  return evictSlot;
}

void HomeActivity::preRenderCarouselFrames() {
  const int bookCount = static_cast<int>(recentBooks.size());
  if (bookCount == 0) return;

  // Build cache key from book paths plus thumb-asset availability so we don't
  // reuse a stale snapshot built before carousel-sized thumbs existed.
  std::string newKey;
  uint64_t newKeyHash = 0;
  buildCarouselCacheKey(recentBooks, renderer, newKey, newKeyHash);

  // Cache hit: same books in same order — reuse without any SD reads
  if (newKey == gCarouselCache.key && gCarouselCache.frameCount > 0) {
    for (int i = 0; i < gCarouselCache.frameCount; ++i) carouselFrames[i] = gCarouselCache.frames[i];
    carouselFramesReady = true;
    carouselFramesInverted = SETTINGS.screenInverted != 0;
    coverRendered = false;
    coverBufferStored = false;
    return;
  }

  // Cache miss: free old cache and re-render
  if (!renderer.getFrameBuffer()) return;
  freeCoverBuffer();  // reclaim 48KB before allocating frames
  gCarouselCache.invalidate();

  if (!allocateCarouselFrameSlots(1)) return;

  const int initialBookIdx = getHighlightedBookIndex();
  const bool loaded = loadCarouselFrameFromDisk(newKeyHash, bookCount, initialBookIdx, 0);
  if (!loaded) renderCarouselFrame(initialBookIdx, 0);
  gCarouselCache.lastCenterIdx = initialBookIdx;
  gCarouselCache.key = newKey;
  gCarouselCache.keyHash = newKeyHash;
  carouselFramesReady = true;
  carouselFramesInverted = SETTINGS.screenInverted != 0;
  coverRendered = false;
  coverBufferStored = false;
  if (!loaded) gCarouselCache.unsavedBookIdx = initialBookIdx;
}

void HomeActivity::onUserInput() {
  lastInputMs = millis();
  inputSinceEnter = true;
  LibraryPrewarm::pause();
}

// Hold off auto sleep while the background Library build runs; a paused build
// does not count. The build task keeps the full CPU clock itself.
bool HomeActivity::preventAutoSleep() { return LibraryPrewarm::working(); }

#if CROSSDINK_APP_CAP_TOUCH
bool HomeActivity::handleCoverLongPress() {
  int x = 0;
  int y = 0;
  if (minimalMenuOpen || mappedInput.wasScreenTouchDown(x, y) || !mappedInput.isScreenTouchHeld(x, y)) {
    heldCoverIndex = -1;
  }
  int index = -1;
  if (!minimalMenuOpen && mappedInput.wasCoverTouchedDown(index)) heldCoverIndex = index;
  if (heldCoverIndex < 0 || !mappedInput.wasScreenLongPress(x, y)) return false;

  // The book from touch-down: the carousel moves the touched cover before the hold fires.
  index = std::exchange(heldCoverIndex, -1);
  mappedInput.suppressCurrentTouchContact();
  if (coverGridUi) coverGridUi->cancelTouch();
  if (packHomeUi) packHomeUi->cancelTouch();
  carouselCoverTouchDownIndex = -1;
  carouselCoverTouchDownWasSelected = false;
  showBookActionMenu(static_cast<size_t>(index));
  return true;
}

void HomeActivity::openBookDialog(std::unique_ptr<Activity>&& child, ActivityResultHandler handler) {
  if (!child) {
    LOG_ERR("HOME", "Cannot allocate book action dialog");
    return;
  }
  LibraryPrewarm::stop(false);  // pushed screens stop Home's loop; don't leave a paused build holding heap
  startActivityForResult(std::move(child), [this, handler = std::move(handler)](const ActivityResult& result) {
    RenderLock lock(*this);
    if (mappedInput.isPressed(MappedInputManager::Button::Confirm)) mappedInput.suppressNextConfirmRelease();
    if (!result.isCancelled && coverWorker.task) {
      // Book actions (delete, rename, clear cache) must not race a cover being written. The next Home frame restarts
      // it.
      joinCoverWorker(/*cancel=*/true);
      std::vector<CoverJob>().swap(coverWorker.jobs);
      recentsLoading = false;
      if (HomeCoverSlots* slots = coverSlots()) slots->refreshPaths();  // covers it made before the cancel
      recentsLoaded = false;
    }
    handler(result);
    requestUpdate();
  });
}

void HomeActivity::reloadAfterBookAction(const std::string& bookPath) {
  auto home =
      makeUniqueNoThrow<HomeActivity>(renderer, mappedInput, HomeMenuItem::NONE, HalDisplay::FAST_REFRESH, bookPath);
  if (!home) {
    LOG_ERR("HOME", "Cannot reload Home after a book action");
    return;
  }
  activityManager.replaceActivity(std::move(home));
}

void HomeActivity::showBookActionMenu(const size_t index) {
  if (index >= recentBooks.size()) return;
  const std::string path = recentBooks[index].path;
  const std::string title =
      recentBooks[index].title.empty() ? path.substr(path.find_last_of('/') + 1) : recentBooks[index].title;

  std::vector<FileBrowserActionActivity::MenuItem> items = BookActions::buildBookActionItems(path, false);
  items.insert(items.begin(), {FileBrowserAction::Rename, StrId::STR_RENAME});
  if (BookActions::canSendNearby(path)) {
    items.push_back({FileBrowserAction::SendNearby, StrId::STR_SEND_NEARBY_BOOK});
  }

  openBookDialog(makeUniqueNoThrow<FileBrowserActionActivity>(renderer, mappedInput, title, std::move(items)),
                 [this, path, title](const ActivityResult& result) {
                   if (result.isCancelled) return;
                   const auto* choice = std::get_if<FileBrowserActionResult>(&result.data);
                   if (!choice) {
                     LOG_ERR("HOME", "Book action result missing");
                     return;
                   }
                   const auto action = static_cast<FileBrowserAction>(choice->action);
                   // These two screens return without a refresh, and can change what Home shows.
                   const bool reloadOnClose =
                       action == FileBrowserAction::ReadingStats || action == FileBrowserAction::SyncProgress;
                   const BookActions::Host host{
                       renderer, mappedInput,
                       [this, path, reloadOnClose](std::unique_ptr<Activity>&& child, ActivityResultHandler handler) {
                         openBookDialog(std::move(child), [this, path, reloadOnClose, handler = std::move(handler)](
                                                              const ActivityResult& childResult) {
                           handler(childResult);
                           if (reloadOnClose) reloadAfterBookAction(path);
                         });
                       },
                       [this, path] { reloadAfterBookAction(path); }};
                   if (BookActions::runSharedAction(action, path, title, host)) return;
                   if (action == FileBrowserAction::Rename) {
                     BookActions::promptRenameFile(
                         host, path, [this](const std::string& newPath) { reloadAfterBookAction(newPath); });
                   } else if (action == FileBrowserAction::Delete) {
                     openBookDialog(makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput,
                                                                            tr(STR_DELETE) + std::string("? "), title),
                                    [this, path](const ActivityResult& confirmation) {
                                      if (!confirmation.isCancelled && BookActions::deleteFile(path))
                                        reloadAfterBookAction({});
                                    });
                   }
                 });
}
#endif

void HomeActivity::loop() {
  // One card lookup for the Stats screen, once Home is on its way to the panel.
  if (firstRenderDone && !syncedStatsPresent && !coverGridUi) showAllDevicesStats();
  {
    // Home's boot renders read covers, stats and carousel frames from the card;
    // a walk running alongside halves that bandwidth and stalls the loop.
    const unsigned long now = millis();
    const bool settled =
        bootWorkSettled.load(std::memory_order_acquire) || now - enteredAtMs >= LIBRARY_PREWARM_SETTLE_FALLBACK_MS;
    const bool quiet = !inputSinceEnter || now - lastInputMs >= LIBRARY_PREWARM_RESUME_MS;
    LibraryPrewarm::tick(settled && quiet && !homeRendering.load(std::memory_order_acquire));
  }

  if (quickActionsLongPowerHandled) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Power)) {
      quickActionsLongPowerHandled = false;
    }
    return;
  }

  if (SETTINGS.longPwrBtn == CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS &&
      mappedInput.isPressed(MappedInputManager::Button::Power) &&
      mappedInput.getHeldTime() >= SETTINGS.getPowerButtonLongPressDuration()) {
    quickActionsLongPowerHandled = true;
    handleShortcutAction(CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS);
    return;
  }

  if (quickActionsPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;

#if CROSSDINK_APP_CAP_TOUCH
  if (handleCoverLongPress()) return;
#endif

  if (packHomeUi) {
    const int touched = packHomeUi->tappedStop(mappedInput);
    if (packHomeUi->app.invalidated()) requestUpdate();
    if (touched >= 0) {
      selectorIndex = touched;
      activatePackSelection();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) backPressSeen = true;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) && backPressSeen && !recentBooks.empty()) {
      onSelectBook(recentBooks.front().path);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activatePackSelection();
      return;
    }
    // One focus ring through every book and entry, in layout order.
    const int count = packHomeUi->stopCount();
    if (count > 0) {
      buttonNavigator.onNext([this, count] {
        selectorIndex = ButtonNavigator::nextIndex(selectorIndex, count);
        requestUpdate();
      });
      buttonNavigator.onPrevious([this, count] {
        selectorIndex = ButtonNavigator::previousIndex(selectorIndex, count);
        requestUpdate();
      });
    }
    return;
  }

  if (coverGridUi) {
    const int touched = coverGridUi->selectedAction(mappedInput);
    if (coverGridUi->app.invalidated()) requestUpdate();
    if (touched >= 0 && touched < getMenuItemCount()) {
      selectorIndex = touched;
      activateCoverGridSelection();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) backPressSeen = true;
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) && backPressSeen && gridHasContinueReading) {
      onSelectBook(recentBooks.front().path);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateCoverGridSelection();
      return;
    }

    const int bookCount = static_cast<int>(recentBooks.size());
    const auto cycleBand = [this](const int base, const int count, const int dir) {
      if (count <= 0) return;
      const int current = selectorIndex - base;
      selectorIndex =
          base + (current < 0 || current >= count ? (dir > 0 ? 0 : count - 1) : (current + count + dir) % count);
      requestUpdate();
    };
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Up}, [&] { cycleBand(0, bookCount, -1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Down}, [&] { cycleBand(0, bookCount, 1); });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left}, [this, &cycleBand] {
      cycleBand(static_cast<int>(recentBooks.size()), 4 + hasPlugins, -1);
    });
    buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right}, [this, &cycleBand] {
      cycleBand(static_cast<int>(recentBooks.size()), 4 + hasPlugins, 1);
    });
    return;
  }

  if (usesMinimalHomeInteraction()) {
    const int pressedFrontButton = mappedInput.getPressedFrontButton();
    const int releasedFrontButton = mappedInput.getReleasedFrontButton();

    if (minimalSuppressInitialFrontRelease) {
      if (releasedFrontButton >= 0) {
        minimalSuppressInitialFrontRelease = false;
        return;
      }
      if (isAnyFrontButtonPressed(mappedInput)) {
        return;
      }
      minimalSuppressInitialFrontRelease = false;
    }

    if (homeBookSwapLongPressHandled) {
      if (releasedFrontButton == HalGPIO::BTN_BACK || !mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK)) {
        homeBookSwapLongPressHandled = false;
      }
      return;
    }

    if (minimalMenuOpen) {
      const auto menuItems = buildMinimalMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
      const int menuCount = static_cast<int>(menuItems.size());
      if (menuCount <= 0) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }

      if (minimalMenuIndex >= menuCount) {
        minimalMenuIndex = menuCount - 1;
      }

      auto activateMinimalMenuAction = [this, &menuItems]() {
        switch (menuItems[minimalMenuIndex].action) {
          case HomeMenuAction::BrowseFiles:
            onFileBrowserOpen();
            break;
          case HomeMenuAction::Library:
            onLibraryOpen();
            break;
          case HomeMenuAction::Plugins:
            onPluginsOpen();
            break;
          case HomeMenuAction::ReadingStats:
            onReadingStatsOpen();
            break;
          case HomeMenuAction::Bookmarks:
            onSavedItemsOpen();
            break;
          case HomeMenuAction::FileTransfer:
            onFileTransferOpen();
            break;
          case HomeMenuAction::Goodies:
            onGoodiesOpen();
            break;
          case HomeMenuAction::ContinueReading:
          case HomeMenuAction::Settings:
            break;
        }
      };

      int touchedMenuIndex = -1;
      if (mappedInput.wasItemTouchedDown(touchedMenuIndex) && touchedMenuIndex >= 0 && touchedMenuIndex < menuCount) {
        if (minimalMenuIndex != touchedMenuIndex) {
          minimalMenuIndex = touchedMenuIndex;
          requestUpdate();
        }
        return;
      }
      if (mappedInput.wasItemTapped(touchedMenuIndex) && touchedMenuIndex >= 0 && touchedMenuIndex < menuCount) {
        minimalMenuIndex = touchedMenuIndex;
        activateMinimalMenuAction();
        return;
      }

      int touchX = 0;
      int touchY = 0;
      if (mappedInput.wasScreenTouchDown(touchX, touchY) &&
          !containsPoint(MinimalTheme::buttonMenuPanelRect(renderer, menuCount), touchX, touchY)) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }

      buttonNavigator.onPreviousPress([this, menuCount] {
        minimalMenuIndex = ButtonNavigator::previousIndex(minimalMenuIndex, menuCount);
        requestUpdate();
      });
      buttonNavigator.onNextPress([this, menuCount] {
        minimalMenuIndex = ButtonNavigator::nextIndex(minimalMenuIndex, menuCount);
        requestUpdate();
      });
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        minimalMenuOpen = false;
        minimalHomeNavIndex = -1;
        requestUpdate();
        return;
      }
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        activateMinimalMenuAction();
      }
      return;
    }

    switch (mappedInput.wasSwipe()) {
      case MappedInputManager::SwipeDir::Down:
        minimalHomeNavIndex = 2;
        onSettingsOpen();
        return;
      case MappedInputManager::SwipeDir::Right:
        minimalHomeNavIndex = 1;
        onMinimalBrowseOpen();
        return;
      case MappedInputManager::SwipeDir::Up:
        minimalHomeNavIndex = 0;
        minimalMenuOpen = true;
        minimalMenuIndex = 0;
        requestUpdate();
        return;
      case MappedInputManager::SwipeDir::Left:
        if (mappedInput.hasTouch() && canSwapHomeBook()) {
          showNextRecentBookOnHome();
          return;
        }
        break;
      case MappedInputManager::SwipeDir::None:
        break;
    }

    if (canSwapHomeBook() && mappedInput.isFrontButtonPressed(HalGPIO::BTN_BACK) &&
        mappedInput.getHeldTime() >= HOME_BOOK_SWAP_LONG_PRESS_MS) {
      homeBookSwapLongPressHandled = true;
      showNextRecentBookOnHome();
      return;
    }

    const int homeNavCount = minimalHomeNavCount(!recentBooks.empty());
    if (minimalHomeNavIndex >= homeNavCount) {
      minimalHomeNavIndex = homeNavCount - 1;
    }

    // Touch readers do not show the front-button hints, so retain their
    // existing side-button handling without moving the non-touch hint focus.
    if (mappedInput.hasTouch()) {
      if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
        minimalHomeNavIndex = minimalHomeNavIndex < 0
                                  ? homeNavCount - 1
                                  : ButtonNavigator::previousIndex(minimalHomeNavIndex, homeNavCount);
        requestUpdate();
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
        minimalHomeNavIndex =
            minimalHomeNavIndex < 0 ? 0 : ButtonNavigator::nextIndex(minimalHomeNavIndex, homeNavCount);
        requestUpdate();
        return;
      }
    }

    auto activateMinimalHomeNav = [this](int index) {
      switch (index) {
        case 0:
          minimalMenuOpen = true;
          minimalMenuIndex = 0;
          requestUpdate();
          break;
        case 1:
          onMinimalBrowseOpen();
          break;
        case 2:
          onSettingsOpen();
          break;
        case 3:
          onContinueReading();
          break;
      }
    };

    int touchedHomeNav = -1;
    if (mappedInput.wasItemTouchedDown(touchedHomeNav) && touchedHomeNav >= 0 && touchedHomeNav < homeNavCount) {
      if (minimalHomeNavIndex != touchedHomeNav) {
        minimalHomeNavIndex = touchedHomeNav;
        requestUpdate();
      }
      return;
    }
    int touchedBookIndex = -1;
    if (mappedInput.wasCoverTouchedDown(touchedBookIndex) && touchedBookIndex >= 0 && !recentBooks.empty()) {
      if (minimalHomeNavIndex != 3) {
        minimalHomeNavIndex = 3;
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasItemTapped(touchedHomeNav) && touchedHomeNav >= 0 && touchedHomeNav < homeNavCount) {
      minimalHomeNavIndex = touchedHomeNav;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (mappedInput.wasCoverTapped(touchedBookIndex) && touchedBookIndex >= 0 && !recentBooks.empty()) {
      minimalHomeNavIndex = 3;
      onContinueReading();
      return;
    }

    if (releasedFrontButton == HalGPIO::BTN_BACK) {
      minimalHomeNavIndex = 0;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_CONFIRM) {
      minimalHomeNavIndex = 1;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_LEFT) {
      minimalHomeNavIndex = 2;
      activateMinimalHomeNav(minimalHomeNavIndex);
      return;
    }
    if (releasedFrontButton == HalGPIO::BTN_RIGHT) {
      if (!recentBooks.empty()) {
        minimalHomeNavIndex = 3;
        activateMinimalHomeNav(minimalHomeNavIndex);
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      onContinueReading();
      return;
    }
    return;
  }

  const bool isCarousel =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const bool carouselTouchOnly = isCarousel && mappedInput.hasTouchHardware();
  const int previousHighlightedBookIdx = getHighlightedBookIndex();
  const int visibleBookCount = getVisibleRecentBookCount();
  const int carouselMenuItemCount =
      isCarousel ? static_cast<int>(buildHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings).size())
                 : 0;

  MappedInputManager::SwipeDir carouselSwipe = MappedInputManager::SwipeDir::None;
  int carouselSwipeStartX = 0;
  int carouselSwipeStartY = 0;
  int carouselSwipeEndX = 0;
  int carouselSwipeEndY = 0;
  const bool hasCarouselSwipe =
      carouselTouchOnly && mappedInput.wasSwipeWithPoints(carouselSwipe, carouselSwipeStartX, carouselSwipeStartY,
                                                          carouselSwipeEndX, carouselSwipeEndY);
  const bool carouselSwipeStartsInMenu =
      hasCarouselSwipe && containsPoint(LyraCarouselTheme::buttonMenuTouchRect(renderer, carouselMenuItemCount),
                                        carouselSwipeStartX, carouselSwipeStartY);
  if (hasCarouselSwipe && carouselMenuTouchDownIndex >= 0) {
    carouselMenuTouchDownIndex = -1;
    requestUpdate();
  }

  // A touch swipe can also satisfy the generic Back gesture. Keep it in the
  // carousel path so a left-edge swipe cannot open the selected book instead.
  if (!hasCarouselSwipe && mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    backPressSeen = true;
  }

  // Minimal and Dashboard already returned through their dedicated home
  // interaction path above. On other themes, Back opens the most recent book.
  // Requiring a press observed on Home ignores the stale release that can
  // arrive after Back closed the previous activity.
  if (!carouselTouchOnly && !hasCarouselSwipe && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      backPressSeen && !recentBooks.empty()) {
    onContinueReading();
    return;
  }

  auto activateHomeMenuAction = [this](const HomeMenuAction action) {
    switch (action) {
      case HomeMenuAction::BrowseFiles:
        onFileBrowserOpen();
        break;
      case HomeMenuAction::ContinueReading:
        onContinueReading();
        break;
      case HomeMenuAction::Library:
        onLibraryOpen();
        break;
      case HomeMenuAction::Plugins:
        onPluginsOpen();
        break;
      case HomeMenuAction::ReadingStats:
        onReadingStatsOpen();
        break;
      case HomeMenuAction::Bookmarks:
        onSavedItemsOpen();
        break;
      case HomeMenuAction::FileTransfer:
        onFileTransferOpen();
        break;
      case HomeMenuAction::Settings:
        onSettingsOpen();
        break;
      case HomeMenuAction::Goodies:
        onGoodiesOpen();
        break;
    }
  };

  auto activateSelectedHomeItem = [this, visibleBookCount, &activateHomeMenuAction]() {
    const auto& metrics = UITheme::getInstance().getMetrics();
    if (!metrics.homeContinueReadingInMenu && selectorIndex < visibleBookCount) {
      openBook(recentBooks[selectorIndex].path);
      return;
    }

    auto menuItems = buildSelectableHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings,
                                                  metrics.homeContinueReadingInMenu && !recentBooks.empty());
    const int menuSelectedIndex = selectorIndex - getHomeMenuSelectionOffset(recentBooks);
    if (menuSelectedIndex < 0 || menuSelectedIndex >= static_cast<int>(menuItems.size())) {
      return;
    }

    activateHomeMenuAction(menuItems[menuSelectedIndex].action);
  };

  if (homeBookSwapLongPressHandled) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      homeBookSwapLongPressHandled = false;
    }
    return;
  }

  if (!isCarousel && canSwapHomeBook() && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() >= HOME_BOOK_SWAP_LONG_PRESS_MS) {
    homeBookSwapLongPressHandled = true;
    showNextRecentBookOnHome();
    return;
  }

  if (static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA &&
      mappedInput.hasTouch() && canSwapHomeBook() && mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Left) {
    showNextRecentBookOnHome();
    return;
  }

  if (isCarousel) {
    const int bookCount = visibleBookCount;
    const int menuItemCount = carouselMenuItemCount;
    bool inCarouselRow = (selectorIndex < bookCount);
    const int menuIdx = inCarouselRow ? 0 : (selectorIndex - bookCount);

    auto handleTouch = [&](const bool activate) {
      int touchedMenuIndex = -1;
      if (!activate && mappedInput.wasItemTouchedDown(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= menuItemCount) return false;
        carouselMenuTouchDownIndex = touchedMenuIndex;
        requestUpdate();
        return true;
      }
      if (activate && mappedInput.wasItemTapped(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= menuItemCount) return false;
        carouselMenuTouchDownIndex = -1;
        const auto menuItems = buildHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
        activateHomeMenuAction(menuItems[touchedMenuIndex].action);
        return true;
      }

      int bookIndex = -1;
      if (bookCount > 0 &&
          (activate ? mappedInput.wasCoverTapped(bookIndex) : mappedInput.wasCoverTouchedDown(bookIndex))) {
        bookIndex = std::clamp(bookIndex, 0, bookCount - 1);
        const int previousSelectorIndex = selectorIndex;
        const bool wasSelectedAtTouchStart = !activate && inCarouselRow && previousSelectorIndex == bookIndex;
        const bool shouldActivateBook =
            activate && ((carouselCoverTouchDownIndex == bookIndex && carouselCoverTouchDownWasSelected) ||
                         (carouselCoverTouchDownIndex < 0 && inCarouselRow && previousSelectorIndex == bookIndex));
        selectorIndex = bookIndex;
        lastCarouselBookIndex = bookIndex;
        if (!activate) {
          carouselCoverTouchDownIndex = bookIndex;
          carouselCoverTouchDownWasSelected = wasSelectedAtTouchStart;
        } else {
          carouselCoverTouchDownIndex = -1;
          carouselCoverTouchDownWasSelected = false;
        }
        if (selectorIndex != previousSelectorIndex) {
          invalidateCoverCache();
          // Touch-down returns early so the selected cover can repaint before
          // the finger lifts; keep the stats/context used by the next action
          // in sync with that new selection.
          updateHighlightedBookContext();
        }
        if (shouldActivateBook) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }
      return false;
    };

    if (!hasCarouselSwipe && handleTouch(/*activate=*/false)) {
      return;
    }
    if (!hasCarouselSwipe && handleTouch(/*activate=*/true)) {
      return;
    }
    // A release outside the icon strip (including a cancelled tap) must clear
    // the transient touch highlight without changing carousel selection.
    if (!hasCarouselSwipe && carouselMenuTouchDownIndex >= 0 && mappedInput.wasScreenTouchReleased()) {
      carouselMenuTouchDownIndex = -1;
      requestUpdate();
      return;
    }

    auto moveRight = [&]() {
      if (inCarouselRow && bookCount > 0) {
        selectorIndex = (selectorIndex + 1) % bookCount;
        lastCarouselBookIndex = selectorIndex;
      } else if (!inCarouselRow) {
        selectorIndex = bookCount + (menuIdx + 1) % menuItemCount;
      }
      requestUpdate();
    };
    auto moveLeft = [&]() {
      if (inCarouselRow && bookCount > 0) {
        selectorIndex = (selectorIndex + bookCount - 1) % bookCount;
        lastCarouselBookIndex = selectorIndex;
      } else if (!inCarouselRow) {
        selectorIndex = bookCount + (menuIdx + menuItemCount - 1) % menuItemCount;
      }
      requestUpdate();
    };

    bool handledHorizontalNav = false;
    if (hasCarouselSwipe) {
      // A swipe that starts in the icon strip is consumed. It must not select
      // an icon or turn into carousel navigation as it passes through one.
      if (carouselSwipeStartsInMenu) return;

      switch (carouselSwipe) {
        case MappedInputManager::SwipeDir::Left:
        case MappedInputManager::SwipeDir::Right:
          if (bookCount <= 0) return;
          if (!inCarouselRow) {
            selectorIndex = std::clamp(lastCarouselBookIndex, 0, bookCount - 1);
            lastCarouselBookIndex = selectorIndex;
            inCarouselRow = true;
            invalidateCoverCache();
          }
          if (carouselSwipe == MappedInputManager::SwipeDir::Left) {
            moveRight();
          } else {
            moveLeft();
          }
          handledHorizontalNav = true;
          break;
        case MappedInputManager::SwipeDir::None:
        case MappedInputManager::SwipeDir::Up:
        case MappedInputManager::SwipeDir::Down:
          break;
      }
    }

    if (!carouselTouchOnly) {
      if (!handledHorizontalNav && mappedInput.wasPressed(MappedInputManager::Button::Right)) {
        moveRight();
      }
      if (!handledHorizontalNav && mappedInput.wasPressed(MappedInputManager::Button::Left)) {
        moveLeft();
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Down)) {
        if (inCarouselRow) {
          lastCarouselBookIndex = selectorIndex;
          selectorIndex = bookCount;
          invalidateCoverCache();
        } else {
          selectorIndex = lastCarouselBookIndex;
          invalidateCoverCache();
        }
        requestUpdate();
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Up)) {
        if (inCarouselRow) {
          lastCarouselBookIndex = selectorIndex;
          selectorIndex = bookCount;
          invalidateCoverCache();
        } else {
          selectorIndex = lastCarouselBookIndex;
          invalidateCoverCache();
        }
        requestUpdate();
      }
    }
  } else {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const auto menuItems = buildSelectableHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings,
                                                        metrics.homeContinueReadingInMenu && !recentBooks.empty());
    // The menu pages by selection (drawButtonMenu), so a swipe is the only way
    // a touch user reaches items past the first page, e.g. Goodies.
    // ponytail: jumps to the last/first item; a menu with 3+ pages skips the
    // middle ones on swipe (buttons still step through them).
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
      const int offset = getHomeMenuSelectionOffset(recentBooks);
      const int next = offset + (swipe == MappedInputManager::SwipeDir::Up ? menuItems.size() - 1 : 0);
      if (next != selectorIndex) {
        selectorIndex = next;
        requestUpdate();
      }
      return;
    }
    auto handleTouch = [&](const bool activate) {
      int touchedBookIndex = -1;
      if (activate ? mappedInput.wasCoverTapped(touchedBookIndex) : mappedInput.wasCoverTouchedDown(touchedBookIndex)) {
        if (touchedBookIndex < 0 || touchedBookIndex >= visibleBookCount) return false;
        const int previousSelectorIndex = selectorIndex;
        selectorIndex = metrics.homeContinueReadingInMenu ? 0 : touchedBookIndex;
        if (activate) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }

      int touchedMenuIndex = -1;
      if (activate ? mappedInput.wasItemTapped(touchedMenuIndex) : mappedInput.wasItemTouchedDown(touchedMenuIndex)) {
        if (touchedMenuIndex < 0 || touchedMenuIndex >= static_cast<int>(menuItems.size())) return false;
        const int previousSelectorIndex = selectorIndex;
        selectorIndex = getHomeMenuSelectionOffset(recentBooks) + touchedMenuIndex;
        if (activate) {
          activateSelectedHomeItem();
        } else if (selectorIndex != previousSelectorIndex) {
          requestUpdate();
        }
        return true;
      }
      return false;
    };

    if (handleTouch(/*activate=*/false)) {
      return;
    }
    if (handleTouch(/*activate=*/true)) {
      return;
    }

    const int menuCount = getMenuItemCount();
    buttonNavigator.onNext([this, menuCount] {
      selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
      requestUpdate();
    });
    buttonNavigator.onPrevious([this, menuCount] {
      selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
      requestUpdate();
    });
  }

  if (getHighlightedBookIndex() != previousHighlightedBookIdx) {
    updateHighlightedBookContext();
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && !(isCarousel && mappedInput.hasTouchHardware())) {
    activateSelectedHomeItem();
  }
}

void HomeActivity::activateCoverGridSelection() {
  if (selectorIndex < 0) return;
  if (selectorIndex < static_cast<int>(recentBooks.size())) {
    onSelectBook(recentBooks[selectorIndex].path);
    return;
  }
  const int tab = selectorIndex - static_cast<int>(recentBooks.size());
  switch (tab) {
    case 0:
      onFileBrowserOpen();
      break;
    case 1:
      onLibraryOpen();
      break;
    case 2:
      if (hasPlugins) {
        onPluginsOpen();
      } else {
        onFileTransferOpen();
      }
      break;
    case 3:
      if (hasPlugins) {
        onFileTransferOpen();
      } else {
        onSettingsOpen();
      }
      break;
    case 4:
      if (hasPlugins) onSettingsOpen();
      break;
  }
}

void HomeActivity::beginPackHome() {
  using ThemePackHome::Action;
  PackHomeUi& ui = *packHomeUi;
  ui.begin(recentBooks, {!recentBooks.empty(), hasBookmarks, hasClippings,
                         ui.mayOpen(Action::Opds) && OPDS_STORE.hasServers(), SETTINGS.shouldTrackReadingStats()});
  // Book cards show their % (the most recent one its KOSync badge): one small read each, here instead of per draw.
  for (int i = 0; i < std::min(static_cast<int>(recentBooks.size()), kMaxCachedBooks); ++i) {
    if (!ui.showsCard(i)) continue;
    cachedBookProgress[i] = loadRecentBookProgress(recentBooks[i], &cachedBookSyncMarks[i]);
    ui.progress[i] = cachedBookProgress[i];
  }

  int stop = -1;
  switch (initialMenuItem) {
    case HomeMenuItem::FILE_BROWSER:
      stop = ui.stopForAction(Action::Files);
      break;
    case HomeMenuItem::LIBRARY:
      stop = ui.stopForAction(Action::Library);
      break;
    case HomeMenuItem::FILE_TRANSFER:
      stop = ui.stopForAction(Action::Transfer);
      break;
    case HomeMenuItem::SETTINGS_MENU:
      stop = ui.stopForAction(Action::Settings);
      break;
    case HomeMenuItem::PLUGINS:
    case HomeMenuItem::NONE:
      break;
  }
  if (stop < 0) stop = ui.stopForBook(selectorIndex);  // the book just read
  selectorIndex = std::max(0, stop);

  // Stats read once here, and only those the layout shows.
  if (ui.shows(ThemePackHome::Stat::Streak)) {
    ReadingStatsDateTime now;
    if (getCurrentLocalReadingStatsDateTime(now)) ui.stats.streak = globalStats.currentReadingStreak(&now.date);
  }
  if (ui.shows(ThemePackHome::Stat::Today)) {
    ReadingStatsDateTime now;
    ui.stats.hasToday = getCurrentLocalDailyReadingDateTime(now) &&
                        DailyReadingStats::secondsFor(readingStatsDayIndex(now.date), ui.stats.todaySeconds);
  }
}

void HomeActivity::activatePackSelection() {
  const PackHomeUi::Target picked = packHomeUi->targetAt(selectorIndex);
  if (picked.book >= 0 && picked.book < static_cast<int>(recentBooks.size())) {
    onSelectBook(recentBooks[picked.book].path);
    return;
  }
  if (picked.entry) openPackEntry(picked.entry->action, picked.entry->path);
}

void HomeActivity::openPackEntry(const ThemePackHome::Action action, const char* path) {
  using ThemePackHome::Action;
  switch (action) {
    case Action::Continue:
      if (!recentBooks.empty()) onSelectBook(recentBooks.front().path);
      return;
    case Action::Library:
      onLibraryOpen();
      return;
    case Action::Files:
      onFileBrowserOpen();
      return;
    case Action::Opds:
      activityManager.goToBrowser();
      return;
    case Action::Transfer:
      onFileTransferOpen();
      return;
    case Action::Settings:
      onSettingsOpen();
      return;
    case Action::Stats:
      onReadingStatsOpen();
      return;
    case Action::Saved:
      onSavedItemsOpen();
      return;
    case Action::Goodies:
      onGoodiesOpen();
      return;
    case Action::Folder:
    case Action::Book:
      // The pack names a card path: it may be gone or renamed.
      if (!Storage.exists(path)) {
        LOG_ERR("HOME", "Theme pack entry not found: %s", path);
        {
          RenderLock lock;
          Toast::show(renderer, tr(STR_NOT_FOUND));
        }
        requestUpdate();
      } else if (action == Action::Folder) {
        activityManager.goToFileBrowser(path);
      } else {
        onSelectBook(path);
      }
      return;
    case Action::Page: {
      // Read from the card now, on the tap; a bad page file leaves Home with a toast.
      auto page = PackPageActivity::open(renderer, mappedInput, path, packHomeUi->has(), 1);
      if (!page) {
        requestUpdate();
        return;
      }
      LibraryPrewarm::stop(false);  // pushed screens stop Home's loop; don't leave a paused build holding heap
      startActivityForResult(std::move(page), [this](const ActivityResult& result) {
        if (const auto* pick = std::get_if<ThemePageResult>(&result.data)) {
          openPackEntry(static_cast<Action>(pick->action), pick->path.c_str());
        }
      });
      return;
    }
  }
}

bool HomeActivity::handleShortcutAction(const CrossPointSettings::SHORT_PWRBTN action) {
  if (action == CrossPointSettings::SHORT_PWRBTN::FILE_BROWSER) {
    onFileBrowserOpen();
    return true;
  }

  if (action != CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS) {
    return false;
  }

  if (quickActionsLongPowerHandled && mappedInput.wasReleased(MappedInputManager::Button::Power)) {
    quickActionsLongPowerHandled = false;
    return true;
  }

  QuickActions::showConfiguredPopup(
      quickActionsPopup, [this] { requestUpdate(); },
      [this](const auto selectedAction) {
        if (selectedAction == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH) {
          // OptionPopup has already dismissed itself. Repaint Home before flushing
          // so the full refresh cannot preserve the popup in the panel image.
          initialRefreshMode = HalDisplay::FULL_REFRESH;
          requestUpdate();
          return;
        }
        dispatchShortcutAction(selectedAction);
      },
      [](const auto selectedAction) {
        return isPowerButtonActionAvailableOutsideReader(selectedAction) ||
               selectedAction == CrossPointSettings::SHORT_PWRBTN::FILE_BROWSER;
      });
  return true;
}

void HomeActivity::render(RenderLock&&) {
  // Hold the background Library walk off the card for the whole frame, and
  // report once Home's first frames and cover work are finished.
  homeRendering.store(true, std::memory_order_release);
  LibraryPrewarm::pause();
  struct RenderScope {
    HomeActivity& home;
    ~RenderScope() {
      if (home.firstRenderDone && home.recentsLoaded && !home.carouselWarmupPending) {
        home.bootWorkSettled.store(true, std::memory_order_release);
      }
      home.homeRendering.store(false, std::memory_order_release);
    }
  } renderScope{*this};

  if (coverWorker.finished.load(std::memory_order_acquire)) {
    joinCoverWorker(/*cancel=*/false);
    applyCoverJobs();
  }

  syncBadgeBox = Rect();  // set again only by a frame that draws the badge live
  if (quickActionsPopup.processRender(renderer, mappedInput)) {
    return;
  }

  invalidatePolarityMismatchedCaches();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  // Home body spans the full screen width; only the vertical safe area applies (user 11/04).
  const int homeX = 0;
  const int homeW = renderer.getScreenWidth();
  const int homeTop = metrics.homeTopPadding + UITheme::getHeaderRect(renderer, 0).y - metrics.topPadding;
  const auto displayHomeBuffer = [this] {
    renderer.displayBuffer(initialRefreshMode);
    initialRefreshMode = HalDisplay::FAST_REFRESH;
  };
  // Cover Grid and a pack Home. Each cover slot's size is noted before the cover is painted, so the
  // first frame already shows the right thumbs.
  const auto finishCoverHome = [&] {
    HomeCoverSlots& slots = *coverSlots();
    displayHomeBuffer();
    if (slots.takeSizesChanged()) {
      // Later size changes start the snapshots over; the first frame's are current.
      if (firstRenderDone) slots.refreshPaths();
      // A running job makes the old sizes; run again once it is done.
      if (recentsLoading) {
        coverReloadPending = true;
      } else {
        recentsLoaded = false;
      }
    }
    firstRenderDone = true;
    // The panel already shows this frame: repaint only for newly resolved artwork or a
    // reload still owed. A started worker repaints when its covers are done.
    if (!recentsLoaded && !recentsLoading && (loadCoverGridThumbnails() || (!recentsLoaded && !recentsLoading))) {
      slots.refreshPaths();
      requestUpdate();
    }
  };

  if (packHomeUi) {
    PackHomeUi& ui = *packHomeUi;
    ui.select(selectorIndex);
    ui.stats.totalSeconds = globalStats.totalReadingSeconds;
    ui.stats.booksRead = globalStats.completedBooks;
    ui.stats.bookProgress = currentBookProgressPercent;
    ui.stats.bookSeconds = currentBookStats.totalReadingSeconds;
    renderer.clearScreen();
    beginSyncBadge();
    ui.render();
    endSyncBadge();
    const auto labels = mappedInput.mapLabels(recentBooks.empty() ? "" : tr(STR_READ), tr(STR_SELECT), tr(STR_DIR_UP),
                                              tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    finishCoverHome();
    return;
  }

  if (coverGridUi) {
    renderer.clearScreen();
    coverGridUi->setSelection(selectorIndex);
    beginSyncBadge();
    coverGridUi->render();
    endSyncBadge();
    const auto labels = mappedInput.mapLabels(gridHasContinueReading ? tr(STR_READ) : "", tr(STR_SELECT),
                                              tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    finishCoverHome();
    return;
  }

  if (usesMinimalHomeInteraction()) {
    renderer.clearScreen();

    if (minimalMenuOpen) {
      GUI.drawHeader(renderer, UITheme::getHeaderRect(renderer, metrics.homeTopPadding), nullptr);
      const auto menuItems = buildMinimalMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
      GUI.drawButtonMenu(
          renderer, Rect{homeX, homeTop, homeW, std::max(0, safe.y + safe.height - homeTop)},
          static_cast<int>(menuItems.size()), minimalMenuIndex,
          [&menuItems](int index) { return menuItems[index].label; },
          [&menuItems](int index) { return menuItems[index].icon; });
      if (showMinimalHomeButtonHints(mappedInput)) {
        const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)), tr(STR_SELECT),
                                                  tr(STR_DIR_UP), tr(STR_DIR_DOWN));
        GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      }
      displayHomeBuffer();
      return;
    }

    // Header band first: the restored cover then covers the band's overlap, as the cover draw does.
    GUI.drawHeader(renderer, UITheme::getHeaderRect(renderer, metrics.homeTopPadding), nullptr);
    bool bufferRestored = coverBufferStored && restoreCoverBuffer();

    coverRectX = homeX;
    coverRectY = homeTop;
    coverRectW = homeW;
    coverRectH = metrics.homeCoverTileHeight;

    beginSyncBadge();
    GUI.drawRecentBookCover(renderer, Rect{homeX, homeTop, homeW, metrics.homeCoverTileHeight}, recentBooks,
                            selectorIndex, coverRendered, coverBufferStored, bufferRestored,
                            std::bind(&HomeActivity::storeCoverBuffer, this),
                            (isDashboardTheme() || hasAnyBookStats(currentBookStats)) ? &currentBookStats : nullptr,
                            currentBookProgressPercent, &globalStats, currentBookChapterTitle.c_str());
    endSyncBadge();

    const int homeNavCount = minimalHomeNavCount(!recentBooks.empty());
    if (minimalHomeNavIndex >= homeNavCount) {
      minimalHomeNavIndex = homeNavCount - 1;
    }
    if (showMinimalHomeButtonHints(mappedInput)) {
      MinimalTheme::setHomeButtonHintSelection(minimalHomeNavIndex);
      GUI.drawButtonHints(renderer, tr(STR_MENU),
                          SETTINGS.isLibraryFileBrowserSwapped() ? tr(STR_LIBRARY) : tr(STR_BROWSE),
                          tr(STR_SETTINGS_SHORT), recentBooks.empty() ? "" : tr(STR_READ));
    }

    displayHomeBuffer();
    // No second paint of the same frame: the covers repaint when their job ends.
    firstRenderDone = true;

    if (!recentsLoaded && !recentsLoading) {
      recentsLoading = true;
      loadRecentCovers(metrics.homeCoverHeight);
    }
    return;
  }

  // Fast path: restore artwork and draw current progress and controls.
  if (carouselFramesReady) {
    uint8_t* frameBuffer = renderer.getFrameBuffer();
    const int bookCount = static_cast<int>(recentBooks.size());
    const bool inCarouselRow = (selectorIndex < bookCount);
    const int centerIdx = inCarouselRow ? selectorIndex : lastCarouselBookIndex;
    int slotIdx = gCarouselCache.findFrameSlot(centerIdx);
    bool saveViewedFrame = false;

    if (frameBuffer && slotIdx < 0 && gCarouselCache.keyHash != 0 && bookCount > 0) {
      const int evictSlot = chooseCarouselEvictionSlot(centerIdx, bookCount);
      if (evictSlot >= 0) {
        if (!loadCarouselFrameFromDisk(gCarouselCache.keyHash, bookCount, centerIdx, evictSlot)) {
          renderCarouselFrame(centerIdx, evictSlot);
          saveViewedFrame = true;
        }
        slotIdx = evictSlot;
      }
    }

    if (frameBuffer && slotIdx >= 0 && carouselFrames[slotIdx]) {
      memcpy(frameBuffer, carouselFrames[slotIdx], renderer.getBufferSize());
      LyraCarouselTheme::setPreRenderIndex(centerIdx);

      // The snapshot contains artwork only; all changing UI uses current state.
      const Rect coverRect{homeX, homeTop, homeW, metrics.homeCoverTileHeight};
      const auto& carouselTheme = static_cast<const LyraCarouselTheme&>(GUI);
      GUI.drawHeader(renderer, UITheme::getHeaderRect(renderer, metrics.homeTopPadding), nullptr);
      GUI.drawCarouselBorder(renderer, coverRect, recentBooks, centerIdx, inCarouselRow);
      beginSyncBadge();
      carouselTheme.drawReadingProgress(renderer, coverRect, recentBooks,
                                        hasAnyBookStats(currentBookStats) ? &currentBookStats : nullptr,
                                        currentBookProgressPercent);
      endSyncBadge();
      const auto menuItems = buildHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings);
      const int menuHighlightIndex = mappedInput.hasTouchHardware()
                                         ? carouselMenuTouchDownIndex
                                         : (inCarouselRow ? -1 : selectorIndex - static_cast<int>(recentBooks.size()));
      GUI.drawButtonMenu(
          renderer, Rect{}, static_cast<int>(menuItems.size()), menuHighlightIndex,
          [&menuItems](int index) { return menuItems[index].label; },
          [&menuItems](int index) { return menuItems[index].icon; });
      const auto labels = mappedInput.mapLabels(tr(STR_READ), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

      displayHomeBuffer();
      if (gCarouselCache.unsavedBookIdx == centerIdx) {
        gCarouselCache.unsavedBookIdx = -1;
        saveViewedFrame = true;
      }
      if (saveViewedFrame) saveCarouselFrameToDisk(gCarouselCache.keyHash, bookCount, centerIdx, slotIdx);
      // The refresh is already running: generate missing thumbnails now; the
      // covers repaint when their job ends.
      firstRenderDone = true;
      if (!recentsLoaded && !recentsLoading) {
        recentsLoading = true;
        loadRecentCovers(metrics.homeCoverHeight);
      }
      return;
    }
  }

  renderer.clearScreen();

  auto menuItems = buildSelectableHomeMenuItems(hasPlugins, hasReadingStats, hasBookmarks, hasClippings,
                                                metrics.homeContinueReadingInMenu && !recentBooks.empty());
  int homeCoverTileHeight = metrics.homeCoverTileHeight;
  if (SETTINGS.uiTheme == CrossPointSettings::UI_THEME::CLASSIC) {
    // Keep the four always-present actions clear of the button-hint strip on
    // shorter displays; any optional actions paginate below them.
    const int menuRows = std::min(4, static_cast<int>(menuItems.size()));
    const int requiredMenuHeight =
        metrics.verticalSpacing + menuRows * metrics.menuRowHeight + std::max(0, menuRows - 1) * metrics.menuSpacing;
    const int maxCoverHeight = safe.y + safe.height - homeTop - metrics.homeMenuTopOffset - requiredMenuHeight;
    homeCoverTileHeight = std::clamp(maxCoverHeight, 0, metrics.homeCoverTileHeight);
  }

  GUI.drawHeader(renderer, UITheme::getHeaderRect(renderer, metrics.homeTopPadding),
                 metrics.homeContinueReadingInMenu && !recentBooks.empty() ? recentBooks[0].title.c_str() : nullptr,
                 nullptr, false, true, true);
  // After the header band: the restored cover covers the band's overlap, as the cover draw does.
  bool bufferRestored = coverBufferStored && restoreCoverBuffer();

  // Record the tile rect so storeCoverBuffer (called from the theme) knows
  // which sub-region of the framebuffer to snapshot. ~16 KB in Portrait
  // instead of the 48 KB full framebuffer the previous bind captured.
  coverRectX = homeX;
  coverRectY = homeTop;
  coverRectW = homeW;
  coverRectH = homeCoverTileHeight;
  if (SETTINGS.uiTheme == CrossPointSettings::UI_THEME::LYRA_CAROUSEL) {
    coverRectH = std::max(
        0, LyraCarouselTheme::artworkBottom(renderer, Rect{homeX, homeTop, homeW, homeCoverTileHeight}) - homeTop);
  }

  beginSyncBadge();
  // Lyra Extended draws here (not the minimal branch above): each tile's %.
  if (isLyraExtendedTheme()) {
    for (int i = 0; i < std::min(static_cast<int>(recentBooks.size()), kMaxCachedBooks); ++i) {
      Lyra3CoversTheme::setTileProgress(i, cachedBookProgress[i]);
    }
  }
  GUI.drawRecentBookCover(renderer, Rect{homeX, homeTop, homeW, homeCoverTileHeight}, recentBooks, selectorIndex,
                          coverRendered, coverBufferStored, bufferRestored,
                          std::bind(&HomeActivity::storeCoverBuffer, this),
                          hasAnyBookStats(currentBookStats) ? &currentBookStats : nullptr, currentBookProgressPercent);
  endSyncBadge();

  const int menuStartY = homeTop + homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int menuEndY = safe.y + safe.height;
  const int menuHeight = std::max(0, menuEndY - menuStartY);

  const bool isCarouselTheme =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const int menuSelectedIndex = isCarouselTheme && mappedInput.hasTouchHardware()
                                    ? carouselMenuTouchDownIndex
                                    : selectorIndex - getHomeMenuSelectionOffset(recentBooks);
  GUI.drawButtonMenu(
      renderer, Rect{homeX, menuStartY, homeW, menuHeight}, static_cast<int>(menuItems.size()), menuSelectedIndex,
      [&menuItems](int index) { return menuItems[index].label; },
      [&menuItems](int index) { return menuItems[index].icon; });

  const char* readLabel = recentBooks.empty() ? "" : tr(STR_READ);
  const auto labels = isCarouselTheme
                          ? mappedInput.mapLabels(readLabel, tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT))
                          : mappedInput.mapLabels(readLabel, tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  displayHomeBuffer();
  // No second paint of the same frame (it held the panel for a whole refresh):
  // the covers repaint when their job ends.
  firstRenderDone = true;

  if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    loadRecentCovers(metrics.homeCoverHeight);
  }

  if (carouselWarmupPending && !carouselFramesReady && recentsLoaded) {
    // Resolve any missing cover thumbs first, then warm the carousel snapshot.
    // Cover generation needs more contiguous heap than the frame cache path.
    carouselWarmupPending = false;
    preRenderCarouselFrames();
    if (carouselFramesReady) {
      requestUpdate();
    }
  }
}

void HomeActivity::renderCarouselFrame(int bookIdx, int slotIdx) {
  if (slotIdx < 0 || slotIdx >= kCarouselFrameCount) {
    LOG_ERR("HOME", "carousel: invalid frame slot %d", slotIdx);
    return;
  }
  uint8_t* frameBuffer = renderer.getFrameBuffer();
  if (!frameBuffer || !gCarouselCache.frames[slotIdx]) return;
  renderCarouselFrameToCurrentBuffer(bookIdx);

  memcpy(gCarouselCache.frames[slotIdx], frameBuffer, renderer.getBufferSize());
  gCarouselCache.frameBookIdx[slotIdx] = bookIdx;
  carouselFrames[slotIdx] = gCarouselCache.frames[slotIdx];
}

void HomeActivity::openBook(const std::string& path) {
  // renderCarouselFrame() uses the same static cache on the render task. Hold
  // its lock while invalidating so a book selection cannot free a destination
  // buffer midway through the snapshot copy.
  {
    RenderLock lock;
    gCarouselCache.invalidate();
    freeCarouselFrames();
  }
  if (Storage.exists(CAROUSEL_CACHE_TMP_PATH)) {
    Storage.remove(CAROUSEL_CACHE_TMP_PATH);
  }
  activityManager.goToReader(path);
}

void HomeActivity::onMinimalBrowseOpen() {
  if (SETTINGS.isLibraryFileBrowserSwapped()) {
    onLibraryOpen();
  } else {
    onFileBrowserOpen();
  }
}

void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }

void HomeActivity::onContinueReading() {
  if (recentBooks.empty()) return;

  const bool isCarousel =
      static_cast<CrossPointSettings::UI_THEME>(SETTINGS.uiTheme) == CrossPointSettings::UI_THEME::LYRA_CAROUSEL;
  const int bookIndex = isCarousel ? getHighlightedBookIndex() : 0;
  if (bookIndex >= 0 && bookIndex < static_cast<int>(recentBooks.size())) {
    openBook(recentBooks[bookIndex].path);
  }
}

void HomeActivity::onLibraryOpen() {
  // Hand the running build to the Library only if it actually opens; a failed
  // open must leave Home's exit path to stop and join the build.
  libraryPrewarmHandOff = true;
  if (!activityManager.goToLibrary()) libraryPrewarmHandOff = false;
}

void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }

void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }

void HomeActivity::onGoodiesOpen() {
#if CROSSDINK_GOODIES
  LibraryPrewarm::stop(false);
  startActivityForResult(std::make_unique<GoodiesActivity>(renderer, mappedInput), [this](const ActivityResult&) {
    mappedInput.suppressNextConfirmRelease();
    requestUpdate();
  });
#endif
}

void HomeActivity::onPluginsOpen() { activityManager.goToPlugins(); }

void HomeActivity::onReadingStatsOpen() {
  if (!SETTINGS.shouldTrackReadingStats()) return;
  // Pushed screens stop Home's loop; don't leave a paused build holding heap.
  LibraryPrewarm::stop(false);
  const int highlightedBookIdx = getHighlightedBookIndex();
  std::string bookTitle =
      highlightedBookIdx >= 0 ? recentBooks[highlightedBookIdx].title : std::string(tr(STR_READING_STATS));
  const bool hasBookStats =
      highlightedBookIdx >= 0 && (FsHelpers::hasEpubExtension(recentBooks[highlightedBookIdx].path) ||
                                  FsHelpers::hasXtcExtension(recentBooks[highlightedBookIdx].path));
  std::string cachePath = hasBookStats ? getRecentBookCachePath(recentBooks[highlightedBookIdx]) : std::string{};
  const bool showBookStats = !cachePath.empty() && BookStatsTracking::isBookEnabled(cachePath);
  if (!showBookStats) {
    cachePath.clear();
    bookTitle = tr(STR_READING_STATS);
  }
  const BookReadingStats displayBookStats = showBookStats ? currentBookStats : BookReadingStats{};
  const float progress = showBookStats ? currentBookProgressPercent : -1.0f;
  auto statsActivity =
      showAllDevicesStats()
          ? std::make_unique<BookStatsActivity>(renderer, mappedInput, bookTitle, cachePath, displayBookStats, progress,
                                                false, 0, globalStats, ensureAllDevicesStats(), true)
          : std::make_unique<BookStatsActivity>(renderer, mappedInput, bookTitle, cachePath, displayBookStats, progress,
                                                false, 0, globalStats, true);
  if (showBookStats) statsActivity->setSyncBookPath(recentBooks[highlightedBookIdx].path);
  startActivityForResult(std::move(statsActivity), [this](const ActivityResult& result) {
    mappedInput.suppressNextConfirmRelease();
    const auto* statsResult = std::get_if<ReadingStatsResult>(&result.data);
    if (statsResult && statsResult->changed) {
      reloadGlobalStats();
      bookStatsCached = false;
      updateHighlightedBookContext();
    }
    requestUpdate();
  });
}

void HomeActivity::onSavedItemsOpen() {
  LibraryPrewarm::stop(false);
  startActivityForResult(std::make_unique<SavedItemsHomeActivity>(renderer, mappedInput),
                         [this](const ActivityResult&) { requestUpdate(); });
}
