#include "BookActions.h"

#include <BookKey.h>
#include <Epub.h>
#include <Epub/EpubRenderMode.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <SdCardFontSystem.h>
#include <Utf8.h>
#include <Xtc.h>
#include <ZipFile.h>

#include <cstdio>

#include "BookmarkStore.h"
#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBookProgress.h"
#include "RecentBooksStore.h"
#include "activities/ActivityManager.h"
#include "activities/boot_sleep/ImageFolderIndex.h"
#include "activities/network/StatsUploadActivity.h"
#include "activities/reader/BookReadingStats.h"
#include "activities/reader/BookStatsActivity.h"
#include "activities/reader/BookStatsTracking.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/GlobalReadingStats.h"
#include "activities/reader/ReaderExitSave.h"
#include "activities/settings/KOReaderSettingsActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "activities/util/OptionPopupActivity.h"
#include "components/Toast.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "sync/BookSyncFile.h"
#include "sync/SyncPending.h"
#include "util/BookCacheUtils.h"
#include "util/BookMoveUtils.h"

namespace BookActions {
namespace {

bool hasReadingStats(const std::string& path) {
  return FsHelpers::hasEpubExtension(path) || FsHelpers::hasXtcExtension(path);
}

// Ask to confirm, run, toast on success, then refresh the host.
void confirmThenRun(const Host& host, const StrId label, const std::string& fullPath, const std::string& title,
                    bool (*run)(const std::string&), const StrId doneMessage) {
  host.open(makeUniqueNoThrow<ConfirmationActivity>(host.renderer, host.mappedInput, confirmationHeading(label), title),
            [host, fullPath, run, doneMessage](const ActivityResult& confirmation) {
              if (!confirmation.isCancelled) {
                if (run(fullPath)) {
                  Toast::show(host.renderer, I18N.get(doneMessage));
                } else {
                  LOG_ERR("BookActions", "Book action failed for: %s", fullPath.c_str());
                }
              }
              host.refresh();
            });
}

std::string bookStatsCachePath(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    return Epub(path, "/.crossdink").getCachePath();
  }
  if (FsHelpers::hasXtcExtension(path)) {
    return Xtc(path, "/.crossdink").getCachePath();
  }
  return "";
}

}  // namespace

std::vector<FileBrowserActionActivity::MenuItem> buildBookActionItems(const std::string& fullPath,
                                                                      const bool includeRemoveFromRecents) {
  std::vector<FileBrowserActionActivity::MenuItem> items;
  items.reserve(includeRemoveFromRecents ? 10 : 9);
  items.push_back({FileBrowserAction::Delete, StrId::STR_DELETE});
  if (hasClearableBookCache(fullPath)) {
    items.push_back({FileBrowserAction::DeleteCache, StrId::STR_DELETE_CACHE});
  }
  if (FsHelpers::hasEpubExtension(fullPath)) {
    items.push_back({FileBrowserAction::EpubRenderMode, StrId::STR_EPUB_RENDER_MODE});
    items.push_back({FileBrowserAction::ResetReaderSettings, StrId::STR_RESET_BOOK_READER_SETTINGS});
  }
  if (hasReadingStats(fullPath)) {
    if (SETTINGS.shouldTrackReadingStats()) {
      const bool bookEnabled = isBookStatsTrackingEnabled(fullPath);
      items.push_back({FileBrowserAction::ToggleBookStatsTracking, StrId::STR_TRACK_READING_STATS,
                       bookEnabled ? StrId::STR_STATE_ON : StrId::STR_STATE_OFF});
      if (bookEnabled) {
        items.push_back({FileBrowserAction::ReadingStats, StrId::STR_READING_STATS});
        items.push_back({FileBrowserAction::DeleteStats, StrId::STR_DELETE_BOOK_STATS});
      }
    }
    items.push_back({FileBrowserAction::ToggleCompleted,
                     isBookCompleted(fullPath) ? StrId::STR_MARK_UNFINISHED : StrId::STR_MARK_FINISHED});
    // XTC books have no KOReader position, but their reading stats still sync.
    items.push_back({FileBrowserAction::SyncProgress, StrId::STR_SYNC_BOOK});
  }
  if (includeRemoveFromRecents) {
    items.push_back({FileBrowserAction::RemoveFromRecents, StrId::STR_REMOVE_FROM_RECENTS_ACTION});
  }
  return items;
}

std::unique_ptr<Activity> createSyncBookActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                 const std::string& fullPath) {
  if (!KOREADER_STORE.hasCredentials()) return makeUniqueNoThrow<KOReaderSettingsActivity>(renderer, mappedInput);
  if (!hasReadingStats(fullPath) || !Storage.exists(fullPath.c_str())) {
    LOG_ERR("BookActions", "Cannot sync missing or unsupported book: %s", fullPath.c_str());
    return {};
  }
  ReaderExitSave::flush();  // the sync reads the saved position and stats
  return makeUniqueNoThrow<StatsUploadActivity>(renderer, mappedInput, fullPath, StatsUploadActivity::Scope::Book);
}

bool hasClearableBookCache(const std::string& path) {
  return FsHelpers::hasEpubExtension(path) || FsHelpers::hasXtcExtension(path);
}

bool canSendNearby(const std::string& path) {
  return FsHelpers::hasEpubExtension(path) || FsHelpers::hasTxtExtension(path) || FsHelpers::hasXtcExtension(path) ||
         FsHelpers::hasPngExtension(path) || FsHelpers::hasBmpExtension(path);
}

// Home and Library run these without a screen change, so the readers' held
// exit writes (ReaderExitSave) must land before the files change under them.
void clearFileMetadata(const std::string& fullPath) {
  ReaderExitSave::flush();
  if (FsHelpers::hasEpubExtension(fullPath)) {
    Epub(fullPath, "/.crossdink").clearCache();
    BookmarkStore::deleteForFilePath(fullPath, "epub");
    ClippingStore::deleteForFilePath(fullPath, "epub");
  } else if (FsHelpers::hasXtcExtension(fullPath)) {
    BookmarkStore::deleteForFilePath(fullPath, "xtc");
  } else if (FsHelpers::hasTxtExtension(fullPath) || FsHelpers::hasMarkdownExtension(fullPath)) {
    BookmarkStore::deleteForFilePath(fullPath, "txt");
  }
}

bool clearBookCache(const std::string& fullPath) {
  ReaderExitSave::flush();
  if (FsHelpers::hasEpubExtension(fullPath) || FsHelpers::hasXtcExtension(fullPath)) {
    return clearBookCachePreservingUserState(fullPath);
  }
  return false;
}

bool deleteBookStats(const std::string& fullPath) {
  ReaderExitSave::flush();
  const std::string cachePath = bookStatsCachePath(fullPath);
  if (cachePath.empty()) {
    return false;
  }
  return BookReadingStats::remove(cachePath);
}

std::unique_ptr<Activity> createReadingStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                     const std::string& fullPath, const std::string& title) {
  const std::string cachePath = bookStatsCachePath(fullPath);
  if (cachePath.empty() || !BookStatsTracking::isEnabled(cachePath)) {
    LOG_ERR("BookActions", "No reading stats for: %s", fullPath.c_str());
    return {};
  }
  if (!Storage.exists(cachePath.c_str()) && !Storage.mkdir(cachePath.c_str())) {
    LOG_ERR("BookActions", "Could not create stats cache for: %s", fullPath.c_str());
    return {};
  }

  const RecentBook book{fullPath, title, {}, {}};
  const float progress = FsHelpers::hasEpubExtension(fullPath) ? RecentBookProgress::loadCachedEpubPercent(book)
                                                               : RecentBookProgress::loadPercent(book);
  const BookReadingStats stats = BookReadingStats::load(cachePath);
  const GlobalReadingStats global = GlobalReadingStats::load();
  auto activity =
      GlobalReadingStats::hasSyncedStats()
          ? makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, cachePath, stats, progress, false, 0,
                                                 global, GlobalReadingStats::loadAggregated(global))
          : makeUniqueNoThrow<BookStatsActivity>(renderer, mappedInput, title, cachePath, stats, progress, false, 0,
                                                 global);
  if (activity) activity->setSyncBookPath(fullPath);
  return activity;
}

bool resetBookReaderSettings(const std::string& fullPath) {
  if (!FsHelpers::hasEpubExtension(fullPath)) {
    return false;
  }
  return EpubReaderActivity::resetBookReaderSettings(fullPath);
}

std::vector<std::string> epubRenderModeOptions() {
  return {I18N.get(StrId::STR_RENDER_MODE_CROSSDINK_DEFAULT), I18N.get(StrId::STR_RENDER_MODE_BALANCED),
          I18N.get(StrId::STR_RENDER_MODE_LIGHT)};
}

uint8_t epubRenderModeDisplayIndex(const uint8_t renderMode) {
  switch (static_cast<EpubRenderMode>(renderMode)) {
    case EpubRenderMode::Balanced:
      return 1;
    case EpubRenderMode::Light:
      return 2;
    case EpubRenderMode::CrossDinkDefault:
    default:
      return 0;
  }
}

uint8_t epubRenderModeForDisplayIndex(const uint8_t displayIndex) {
  switch (displayIndex) {
    case 1:
      return static_cast<uint8_t>(EpubRenderMode::Balanced);
    case 2:
      return static_cast<uint8_t>(EpubRenderMode::Light);
    case 0:
    default:
      return static_cast<uint8_t>(EpubRenderMode::CrossDinkDefault);
  }
}

std::string confirmationHeading(const StrId actionLabelId) {
  return std::string(tr(STR_CONFIRM)) + ": " + std::string(I18N.get(actionLabelId));
}

bool isBookCompleted(const std::string& fullPath) {
  const std::string cachePath = bookStatsCachePath(fullPath);
  return !cachePath.empty() && BookReadingStats::load(cachePath).isCompleted;
}

bool isListedBookCompleted(const std::string& fullPath) {
  std::string cachePath;
  bool found;
  if (FsHelpers::hasEpubExtension(fullPath)) {
    cachePath = Epub::cachePathForFilePath(fullPath, "/.crossdink");
    found = Storage.exists(cachePath.c_str());
    // Not opened since /.crossdink: read the path-keyed /.crosspoint stats
    // instead of copying that cache in the way opening the book does.
    if (!found) {
      cachePath = "/.crosspoint/epub_" + std::to_string(ZipFile::fnvHash64(fullPath.c_str(), fullPath.size()));
      found = Storage.exists(cachePath.c_str());
    }
  } else if (FsHelpers::hasXtcExtension(fullPath)) {
    cachePath = Xtc(fullPath, "/.crossdink").getCachePath();
    found = Storage.exists(cachePath.c_str());
  } else {
    return false;
  }
  return found && BookReadingStats::load(cachePath).isCompleted;
}

bool isBookStatsTrackingEnabled(const std::string& fullPath) {
  return BookStatsTracking::isBookEnabled(bookStatsCachePath(fullPath));
}

bool toggleBookStatsTracking(const std::string& fullPath, bool& enabled) {
  if (!hasReadingStats(fullPath) || !SETTINGS.shouldTrackReadingStats()) return false;
  const std::string cachePath = bookStatsCachePath(fullPath);
  enabled = !BookStatsTracking::isBookEnabled(cachePath);
  if (BookStatsTracking::setBookEnabled(cachePath, enabled)) return true;
  enabled = BookStatsTracking::isBookEnabled(cachePath);
  return false;
}

bool toggleBookCompleted(const std::string& fullPath, const std::string& displayName, bool& completed) {
  ReaderExitSave::flush();
  const bool isEpub = FsHelpers::hasEpubExtension(fullPath);
  const bool isXtc = FsHelpers::hasXtcExtension(fullPath);
  if (!isEpub && !isXtc) {
    return false;
  }

  Epub epub(fullPath, "/.crossdink");
  Xtc xtc(fullPath, "/.crossdink");
  std::string cachePath;
  if (isEpub) {
    epub.setupCacheDir();
    cachePath = epub.getCachePath();
  } else {
    if (!xtc.load()) {
      return false;
    }
    xtc.setupCacheDir();
    cachePath = xtc.getCachePath();
  }

  BookReadingStats stats = BookReadingStats::load(cachePath);
  completed = !stats.isCompleted;
  stats.setCompleted(completed);
  const bool trackStats = BookStatsTracking::isEnabled(cachePath);

  if (!stats.save(cachePath)) {
    LOG_ERR("BookActions", "Could not save completion for: %s", fullPath.c_str());
    return false;
  }
  SyncPending::mark(fullPath, SyncPending::STATS_BIT);
  BookSyncFile::onFinishedChanged(fullPath, completed);
  if (trackStats) {
    GlobalReadingStats globalStats = GlobalReadingStats::load();
    if (completed) {
      globalStats.completedBooks++;
    } else if (globalStats.completedBooks > 0) {
      globalStats.completedBooks--;
    }
    globalStats.save();
  }

  // Changing completion status does not open a book. The reader adds it to
  // recents if it is opened again after being marked unfinished.
  if (SETTINGS.removeReadBooksFromRecents && completed) RECENT_BOOKS.removeByPath(fullPath);

  if (isEpub && completed && SETTINGS.moveFinishedToReadFolder && fullPath.rfind("/Read/", 0) != 0) {
    // The EPUB was never loaded here, so getTitle()/getAuthor() are empty.
    // Read only its metadata so the moved bookmarks and clippings keep their titles.
    std::string title;
    std::string author;
    if (!epub.loadMetadata(title, author)) {
      LOG_ERR("BookActions", "Could not load metadata for completed book: %s", fullPath.c_str());
    }
    if (title.empty()) title = displayName.empty() ? fullPath.substr(fullPath.find_last_of('/') + 1) : displayName;
    const std::string oldCachePath = epub.getCachePath();
    const std::string dstPath = BookMoveUtils::buildReadFolderDestination(fullPath);
    LOG_INF("BookActions", "Moving completed epub: %s -> %s", fullPath.c_str(), dstPath.c_str());
    if (!bookkey::moveFile(fullPath, dstPath)) {
      LOG_ERR("BookActions", "Failed to move book to 'Read' folder");
      snprintf(APP_STATE.pendingAlertTitle, sizeof(APP_STATE.pendingAlertTitle), "%s",
               tr(STR_MOVE_TO_READ_FAILED_TITLE));
      snprintf(APP_STATE.pendingAlertBody, sizeof(APP_STATE.pendingAlertBody), tr(STR_MOVE_TO_READ_FAILED_BODY),
               displayName.c_str());
      APP_STATE.pendingAlertGoHomeOnBack.store(false, std::memory_order_relaxed);
      APP_STATE.hasPendingAlert.store(true, std::memory_order_release);
      return true;
    }

    BookMoveUtils::migrateMovedEpubState(fullPath, dstPath, oldCachePath, title, author,
                                         !SETTINGS.removeReadBooksFromRecents);
  }

  return true;
}

bool runSharedAction(const FileBrowserAction action, const std::string& fullPath, const std::string& title,
                     const Host& host) {
  switch (action) {
    case FileBrowserAction::ToggleBookStatsTracking: {
      bool enabled = false;
      const bool toggled = toggleBookStatsTracking(fullPath, enabled);
      const std::string message = std::string(tr(STR_TRACK_READING_STATS)) + " " +
                                  (!toggled  ? tr(STR_FAILED_LOWER)
                                   : enabled ? tr(STR_ENABLED)
                                             : tr(STR_DISABLED));
      Toast::show(host.renderer, message.c_str());
      host.refresh();
      return true;
    }
    case FileBrowserAction::ToggleCompleted: {
      bool completed = false;
      if (toggleBookCompleted(fullPath, title, completed)) {
        Toast::show(host.renderer, completed ? tr(STR_MARKED_FINISHED) : tr(STR_MARKED_UNFINISHED));
      }
      host.refresh();
      return true;
    }
    case FileBrowserAction::ReadingStats:
      // The activity manager repaints the host when the stats screen closes.
      host.open(createReadingStatsActivity(host.renderer, host.mappedInput, fullPath, title),
                [](const ActivityResult&) {});
      return true;
    case FileBrowserAction::DeleteCache:
      confirmThenRun(host, StrId::STR_DELETE_CACHE, fullPath, title, clearBookCache, StrId::STR_BOOK_CACHE_DELETED);
      return true;
    case FileBrowserAction::DeleteStats:
      confirmThenRun(host, StrId::STR_DELETE_BOOK_STATS, fullPath, title, deleteBookStats,
                     StrId::STR_BOOK_STATS_DELETED);
      return true;
    case FileBrowserAction::ResetReaderSettings:
      confirmThenRun(host, StrId::STR_RESET_BOOK_READER_SETTINGS, fullPath, title, resetBookReaderSettings,
                     StrId::STR_BOOK_READER_SETTINGS_RESET);
      return true;
    case FileBrowserAction::EpubRenderMode:
      host.open(
          makeUniqueNoThrow<OptionPopupActivity>(
              host.renderer, host.mappedInput, StrId::STR_EPUB_RENDER_MODE, epubRenderModeOptions(),
              epubRenderModeDisplayIndex(EpubReaderActivity::loadBookRenderMode(fullPath))),
          [host, fullPath](const ActivityResult& selectionResult) {
            const auto* selection = std::get_if<OptionSelectionResult>(&selectionResult.data);
            if (!selectionResult.isCancelled && selection != nullptr &&
                !EpubReaderActivity::saveBookRenderMode(fullPath, epubRenderModeForDisplayIndex(selection->index))) {
              LOG_ERR("BookActions", "Failed to save render mode for: %s", fullPath.c_str());
            }
            host.refresh();
          });
      return true;
    case FileBrowserAction::SyncProgress:
      if (auto sync = createSyncBookActivity(host.renderer, host.mappedInput, fullPath)) {
        host.open(std::move(sync), [](const ActivityResult&) {});
      } else {
        Toast::show(host.renderer, tr(STR_SYNC_FAILED_MSG));
      }
      return true;
    case FileBrowserAction::SendNearby:
      activityManager.goToNearbyBookSend(fullPath, false);
      return true;
    default:
      return false;
  }
}

void promptRenameFile(const Host& host, const std::string& fullPath,
                      std::function<void(const std::string&)> onRenamed) {
  constexpr size_t NAME_BUFFER_SIZE = 500;
  const std::string entry = fullPath.substr(fullPath.find_last_of('/') + 1);
  const size_t dot = entry.rfind('.');
  const std::string extension = dot == std::string::npos ? std::string{} : entry.substr(dot);
  if (entry.size() <= extension.size() || extension.size() + 1 >= NAME_BUFFER_SIZE) {
    LOG_ERR("BookActions", "Invalid rename source: %s", entry.c_str());
    return;
  }

  const std::string initialStem = utf8ComposeNfc(entry.substr(0, entry.size() - extension.size()));
  const size_t maxStemLength = NAME_BUFFER_SIZE - extension.size() - 1;
  host.open(makeUniqueNoThrow<KeyboardEntryActivity>(host.renderer, host.mappedInput, tr(STR_RENAME), initialStem,
                                                     maxStemLength, InputType::Text, 1),
            [fullPath, entry, extension, onRenamed = std::move(onRenamed)](const ActivityResult& result) {
              if (result.isCancelled) return;
              const auto* keyboardResult = std::get_if<KeyboardResult>(&result.data);
              if (!keyboardResult) {
                LOG_ERR("BookActions", "Rename returned an unexpected result");
                return;
              }
              const std::string newEntry = keyboardResult->text + extension;
              if (newEntry.size() >= NAME_BUFFER_SIZE || !FsHelpers::isSafePathComponent(newEntry)) {
                LOG_ERR("BookActions", "Invalid rename target: %s", newEntry.c_str());
                return;
              }
              if (newEntry == utf8ComposeNfc(entry)) return;

              const std::string newPath = fullPath.substr(0, fullPath.find_last_of('/') + 1) + newEntry;
              if (Storage.exists(newPath.c_str())) {
                LOG_ERR("BookActions", "Rename target already exists: %s", newPath.c_str());
                return;
              }

              const auto migration = BookMoveUtils::renameFilePreservingBookState(fullPath, newPath);
              if (migration != BookMoveUtils::RenameMigrationResult::Success &&
                  migration != BookMoveUtils::RenameMigrationResult::KeepRenamed) {
                LOG_ERR("BookActions", "Could not rename file while preserving reader state: %s -> %s",
                        fullPath.c_str(), newPath.c_str());
                return;
              }
              if (migration == BookMoveUtils::RenameMigrationResult::KeepRenamed) {
                LOG_ERR("BookActions", "Rename kept new path after incomplete state rollback: %s", newPath.c_str());
              }

              library::invalidateLibraryIndex();
              ImageFolderIndex::invalidateForPath(fullPath.c_str());
              ImageFolderIndex::invalidateForPath(newPath.c_str());
              sdFontSystem.markRegistryDirtyForPath(fullPath.c_str());
              sdFontSystem.markRegistryDirtyForPath(newPath.c_str());
              onRenamed(newPath);
            });
}

bool deleteFile(const std::string& fullPath) {
  library::invalidateLibraryIndex();
  clearFileMetadata(fullPath);  // before the file goes: the book cache is keyed by its content
  if (!Storage.remove(fullPath.c_str())) {
    LOG_ERR("BookActions", "Failed to delete file: %s", fullPath.c_str());
    return false;
  }
  ImageFolderIndex::invalidateForPath(fullPath.c_str());
  sdFontSystem.markRegistryDirtyForPath(fullPath.c_str());
  RECENT_BOOKS.removeByPath(fullPath);
  return true;
}

}  // namespace BookActions
