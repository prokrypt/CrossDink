#include "BookmarkStore.h"

#include <HalStorage.h>
#include <InPlaceFileWrite.h>
#include <Logging.h>
#include <Memory.h>
#include <Serialization.h>
#include <uzlib.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <string_view>

namespace {
constexpr uint8_t LEGACY_VERSION = 2;
constexpr uint8_t COUNT_U16_VERSION = 3;
constexpr uint8_t PARAGRAPH_ANCHOR_VERSION = 4;
constexpr uint8_t VERSION = 5;
// Stored count is uint16_t in v3+, but we keep an in-memory safety cap for ESP32-C3 RAM.
constexpr uint16_t MAX_BOOKMARKS = 1024;
constexpr size_t INITIAL_BOOKMARK_RESERVE = 8;
constexpr char BOOKMARKS_DIR[] = "/.crossdink/bookmarks";
// Second copy of each file, outside BOOKMARKS_DIR so its listings stay one entry per book.
constexpr char BOOKMARKS_BACKUP_DIR[] = "/.crossdink/bookmarks_backup";
// Bounds the read of a corrupt file; 1024 records take 127 KB.
constexpr size_t MAX_FILE_BYTES = 256 * 1024;
constexpr char READ_FOLDER[] = "/Read";

// Read-folder books whose /bookmarks scan found no orphaned file this boot (path CRCs, ring buffer).
// In-app moves migrate directly; an orphan from an outside move is picked up after the next boot.
constexpr size_t READ_SCAN_MISS_SLOTS = 16;
uint32_t readScanMisses[READ_SCAN_MISS_SLOTS];
size_t readScanMissCount = 0;

bool readScanMissed(const uint32_t crc) {
  const size_t n = std::min(readScanMissCount, READ_SCAN_MISS_SLOTS);
  return std::find(readScanMisses, readScanMisses + n, crc) != readScanMisses + n;
}

struct BookmarkFileHeader {
  std::string title;
  std::string author;
  std::string path;
  std::string bookType;
  uint16_t count = 0;
};

std::string currentStoreFilePathForBook(const std::string& filePath, const std::string& bookType) {
  const uint32_t crc = uzlib_crc32(filePath.data(), static_cast<unsigned int>(filePath.size()), 0);
  return std::string(BOOKMARKS_DIR) + "/" + bookType + "_" + std::to_string(crc) + ".bin";
}

std::string legacyStoreFilePathForBook(const std::string& filePath, const std::string& bookType) {
  return std::string(BOOKMARKS_DIR) + "/" + bookType + "_" + std::to_string(std::hash<std::string>{}(filePath)) +
         ".bin";
}

std::string backupStorePath(const std::string& path) { return BOOKMARKS_BACKUP_DIR + path.substr(path.rfind('/')); }

bool readBookmarkCount(FsFile& file, const uint8_t version, uint16_t& count) {
  if (version == LEGACY_VERSION) {
    uint8_t legacyCount = 0;
    serialization::readPod(file, legacyCount);
    count = legacyCount;
    return true;
  }

  if (version == COUNT_U16_VERSION || version == PARAGRAPH_ANCHOR_VERSION || version == VERSION) {
    serialization::readPod(file, count);
    return true;
  }

  return false;
}

bool onPage(const Bookmark& bookmark, const uint16_t spine, const float start, const int pageCount) {
  if (pageCount <= 0 || bookmark.spineIndex != spine || bookmark.progress < start) return false;
  // A bookmark synced by CrossInk can sit at the chapter's very end. Compare page
  // starts so rounding start + slice down cannot leave it off the last page.
  if (bookmark.progress == 1.0f) return start >= static_cast<float>(pageCount - 1) / static_cast<float>(pageCount);
  return bookmark.progress < start + 1.0f / static_cast<float>(pageCount);
}

bool bookmarksMatchIdentity(const Bookmark& a, const Bookmark& b) {
  return a.spineIndex == b.spineIndex && a.progress == b.progress;
}

bool mergeBookmarks(std::vector<Bookmark>& dst, const std::vector<Bookmark>& src) {
  bool mergedAny = false;
  for (const auto& bookmark : src) {
    const auto it = std::find_if(dst.begin(), dst.end(),
                                 [&](const Bookmark& existing) { return bookmarksMatchIdentity(existing, bookmark); });
    if (it != dst.end()) {
      continue;
    }
    if (dst.size() >= MAX_BOOKMARKS) {
      LOG_ERR("BKS", "Bookmark limit (%u) reached while merging legacy bookmarks", MAX_BOOKMARKS);
      break;
    }
    dst.push_back(bookmark);
    mergedAny = true;
  }
  return mergedAny;
}

bool deleteBookmarkStorePath(const std::string& path, const std::string& reasonTag) {
  const auto removeIfPresent = [&reasonTag](const std::string& target) {
    if (!Storage.exists(target.c_str()) || Storage.remove(target.c_str())) return true;
    LOG_ERR("BKS", "Failed to delete %s bookmark file: %s", reasonTag.c_str(), target.c_str());
    return false;
  };
  // The backup goes last: it is only read while the file itself exists.
  return removeIfPresent(path) && removeIfPresent(backupStorePath(path));
}

std::string fileNameFromPath(const std::string& path) {
  const size_t lastSlash = path.rfind('/');
  return (lastSlash != std::string::npos) ? path.substr(lastSlash + 1) : path;
}

bool isInReadFolder(const std::string& path) {
  constexpr size_t n = sizeof(READ_FOLDER) - 1;
  return path.size() > n && path.compare(0, n, READ_FOLDER) == 0 && path[n] == '/';
}

bool isReadFolderCollisionVariant(const std::string& originalBase, const std::string& candidateBase) {
  if (candidateBase.size() <= originalBase.size() + 4) {
    return false;
  }
  if (candidateBase.compare(0, originalBase.size(), originalBase) != 0) {
    return false;
  }
  if (candidateBase.compare(originalBase.size(), 2, " (") != 0 || candidateBase.back() != ')') {
    return false;
  }
  for (size_t i = originalBase.size() + 2; i + 1 < candidateBase.size(); i++) {
    if (candidateBase[i] < '0' || candidateBase[i] > '9') {
      return false;
    }
  }
  return true;
}

bool resolveMovedToReadDestinationPath(const std::string& originalPath, std::string& resolvedPath) {
  const std::string fileName = fileNameFromPath(originalPath);
  if (fileName.empty() || !Storage.exists(READ_FOLDER)) {
    return false;
  }

  const std::string exactPath = std::string(READ_FOLDER) + "/" + fileName;
  if (Storage.exists(exactPath.c_str())) {
    resolvedPath = exactPath;
    return true;
  }

  const size_t dotPos = fileName.rfind('.');
  const std::string originalBase = (dotPos != std::string::npos) ? fileName.substr(0, dotPos) : fileName;
  const std::string originalExt = (dotPos != std::string::npos) ? fileName.substr(dotPos) : "";

  std::string matchedPath;
  size_t matchCount = 0;
  for (const auto& entry : Storage.listFiles(READ_FOLDER)) {
    const std::string candidateName = entry.c_str();
    const size_t candidateDotPos = candidateName.rfind('.');
    const std::string candidateBase =
        (candidateDotPos != std::string::npos) ? candidateName.substr(0, candidateDotPos) : candidateName;
    const std::string candidateExt =
        (candidateDotPos != std::string::npos) ? candidateName.substr(candidateDotPos) : "";

    if (candidateExt != originalExt || !isReadFolderCollisionVariant(originalBase, candidateBase)) {
      continue;
    }

    matchedPath = std::string(READ_FOLDER) + "/" + candidateName;
    matchCount++;
    if (matchCount > 1) {
      return false;
    }
  }

  if (matchCount == 1) {
    resolvedPath = matchedPath;
    return true;
  }
  return false;
}

bool readBookmarkFileHeader(const std::string& fullPath, const char* name, BookmarkFileHeader& header) {
  FsFile f;
  if (!Storage.openFileForRead("BKS", fullPath, f)) {
    return false;
  }

  if (f.available() < static_cast<int>(sizeof(uint8_t))) {
    f.close();
    return false;
  }
  uint8_t version;
  serialization::readPod(f, version);
  if (version != LEGACY_VERSION && version != COUNT_U16_VERSION && version != PARAGRAPH_ANCHOR_VERSION &&
      version != VERSION) {
    f.close();
    return false;
  }

  if (f.available() < static_cast<int>(version == LEGACY_VERSION ? sizeof(uint8_t) : sizeof(uint16_t))) {
    f.close();
    return false;
  }
  if (!readBookmarkCount(f, version, header.count)) {
    f.close();
    return false;
  }

  auto readCheckedString = [&f](std::string& s) -> bool {
    uint32_t len;
    if (f.available() < static_cast<int>(sizeof(len))) return false;
    serialization::readPod(f, len);
    if (f.available() < static_cast<int>(len)) return false;
    s.resize(len);
    f.read(reinterpret_cast<uint8_t*>(&s[0]), len);
    return true;
  };

  if (!readCheckedString(header.title) || !readCheckedString(header.author) || !readCheckedString(header.path)) {
    f.close();
    return false;
  }
  f.close();

  header.bookType = "epub";
  const std::string nameStr = name ? name : "";
  const size_t underscorePos = nameStr.find('_');
  if (underscorePos != std::string::npos) {
    header.bookType = nameStr.substr(0, underscorePos);
  }
  return true;
}
}  // namespace

BookmarkStore BookmarkStore::instance;

bool BookmarkStore::loadForBook(const std::string& filePath, const std::string& title, const std::string& author,
                                const std::string& bookType) {
  if (bookType != "epub" && bookType != "xtc" && bookType != "txt") {
    LOG_ERR("BKS", "Unknown book type: %s", bookType.c_str());
    return false;
  }

  bookFilePath = filePath;
  bookTitle = title;
  bookAuthor = author;
  dirty = false;
  bookmarks.clear();
  if (bookmarks.capacity() < INITIAL_BOOKMARK_RESERVE) {
    bookmarks.reserve(INITIAL_BOOKMARK_RESERVE);
  }

  storeFilePath = currentStoreFilePathForBook(filePath, bookType);
  const std::string legacyStoreFilePath = legacyStoreFilePathForBook(filePath, bookType);
  const bool hasCurrentFile = Storage.exists(storeFilePath.c_str());
  const bool hasLegacyFile = legacyStoreFilePath != storeFilePath && Storage.exists(legacyStoreFilePath.c_str());

  if (!hasCurrentFile && !hasLegacyFile) {
    const uint32_t pathCrc = uzlib_crc32(filePath.data(), static_cast<unsigned int>(filePath.size()), 0);
    if (bookType == "epub" && isInReadFolder(filePath) && !readScanMissed(pathCrc) && Storage.exists(BOOKMARKS_DIR)) {
      for (const auto& name : Storage.listFiles(BOOKMARKS_DIR)) {
        BookmarkFileHeader header;
        const std::string fullPath = std::string(BOOKMARKS_DIR) + "/" + name.c_str();
        if (!readBookmarkFileHeader(fullPath, name.c_str(), header)) continue;
        if (header.bookType != bookType || header.count == 0 || Storage.exists(header.path.c_str())) continue;
        if (!title.empty() && !header.title.empty() && header.title != title) continue;
        if (!author.empty() && !header.author.empty() && header.author != author) continue;

        std::string resolvedMovedPath;
        if (!resolveMovedToReadDestinationPath(header.path, resolvedMovedPath) || resolvedMovedPath != filePath) {
          continue;
        }

        if (migrateForFilePath(header.path, filePath, title, author, bookType)) {
          return loadForBook(filePath, title, author, bookType);
        }
        return true;  // migration failed: not a miss, retry on the next open
      }
      readScanMisses[readScanMissCount++ % READ_SCAN_MISS_SLOTS] = pathCrc;
    }

    return true;
  }

  bool loadedAny = false;
  bool needsRewrite = false;

  bool currentLoaded = false;
  if (hasCurrentFile) {
    bool currentNeedsRewrite = false;
    if (readFromFile(storeFilePath, bookmarks, currentNeedsRewrite)) {
      loadedAny = true;
      currentLoaded = true;
      needsRewrite = currentNeedsRewrite;
    } else {
      LOG_ERR("BKS", "Failed to load canonical bookmark file: %s", storeFilePath.c_str());
    }
  }

  if (hasLegacyFile) {
    bool legacyNeedsRewrite = false;
    std::vector<Bookmark> legacyBookmarks;
    if (readFromFile(legacyStoreFilePath, legacyBookmarks, legacyNeedsRewrite)) {
      const bool mergedLegacyBookmarks = mergeBookmarks(bookmarks, legacyBookmarks);
      loadedAny = true;
      bool canDeleteLegacyFile = currentLoaded;

      if (!hasCurrentFile || mergedLegacyBookmarks || legacyNeedsRewrite || needsRewrite) {
        dirty = true;
        saveToFile();
        canDeleteLegacyFile = !dirty;
      }

      if (canDeleteLegacyFile) {
        if (deleteBookmarkStorePath(legacyStoreFilePath, "legacy")) {
          LOG_INF("BKS", "Migrated legacy bookmark store: %s -> %s", legacyStoreFilePath.c_str(),
                  storeFilePath.c_str());
        }
      }
    } else {
      LOG_ERR("BKS", "Failed to load legacy bookmark file: %s", legacyStoreFilePath.c_str());
    }
  }

  if (!loadedAny) {
    return false;
  }

  if (needsRewrite && !hasLegacyFile) {
    dirty = true;
    saveToFile();
  }

  return true;
}

void BookmarkStore::unload() {
  if (dirty) saveToFile();
  bookmarks.clear();
  bookFilePath.clear();
  bookTitle.clear();
  bookAuthor.clear();
  storeFilePath.clear();
  dirty = false;
}

BookmarkStore::AddResult BookmarkStore::addBookmark(uint16_t spineIndex, float progress, int pageCount,
                                                    const char* chapterTitle, uint16_t paragraphIndex,
                                                    const char* snippet) {
  std::erase_if(bookmarks, [&](const Bookmark& b) { return onPage(b, spineIndex, progress, pageCount); });

  if (bookmarks.size() >= MAX_BOOKMARKS) {
    LOG_ERR("BKS", "Bookmark limit (%u) reached", MAX_BOOKMARKS);
    return AddResult::LimitReached;
  }

  Bookmark bm{};
  bm.spineIndex = spineIndex;
  bm.progress = progress;
  bm.timestamp = 0;  // ESP32-C3 has no battery-backed RTC; reserved for future use
  snprintf(bm.chapterTitle, sizeof(bm.chapterTitle), "%s", chapterTitle ? chapterTitle : "");
  bm.paragraphIndex = paragraphIndex;
  snprintf(bm.snippet, sizeof(bm.snippet), "%s", snippet ? snippet : "");

  bookmarks.push_back(bm);
  dirty = true;
  return AddResult::Added;
}

void BookmarkStore::removeBookmarkForPage(uint16_t spineIndex, float pageProgress, int pageCount) {
  auto it = std::find_if(bookmarks.begin(), bookmarks.end(),
                         [&](const Bookmark& b) { return onPage(b, spineIndex, pageProgress, pageCount); });
  if (it == bookmarks.end()) return;

  bookmarks.erase(it);
  dirty = true;
}

bool BookmarkStore::removeBookmarkAt(size_t index) {
  if (index >= bookmarks.size()) return false;

  bookmarks.erase(bookmarks.begin() + index);
  dirty = true;
  saveToFile();
  return true;
}

bool BookmarkStore::hasBookmarkForPage(uint16_t spineIndex, float pageProgress, int pageCount) {
  return std::any_of(bookmarks.begin(), bookmarks.end(),
                     [&](const Bookmark& b) { return onPage(b, spineIndex, pageProgress, pageCount); });
}

void BookmarkStore::saveToFile() {
  if (!dirty || storeFilePath.empty()) return;
  if (bookmarks.empty()) {
    deleteBookmarkStorePath(storeFilePath, "empty");
    dirty = false;
    return;
  }
  if (writeToFile()) dirty = false;
}

void BookmarkStore::clearAll() {
  if (!storeFilePath.empty() && !deleteBookmarkStorePath(storeFilePath, "cleared")) return;
  bookmarks.clear();
  dirty = false;
}

bool BookmarkStore::readFromFile() {
  bool needsRewrite = false;
  if (!readFromFile(storeFilePath, bookmarks, needsRewrite)) {
    return false;
  }

  if (needsRewrite) {
    dirty = true;
    saveToFile();
    LOG_DBG("BKS", "Migrated bookmark file to version %u", VERSION);
  }
  return true;
}

bool BookmarkStore::readFromFile(const std::string& path, std::vector<Bookmark>& out, bool& needsRewrite) const {
  needsRewrite = false;
  if (readCopy(path, out, needsRewrite)) return true;
  // A save torn mid-write leaves the file unreadable; its backup was written first.
  const std::string backup = backupStorePath(path);
  if (!Storage.exists(backup.c_str()) || !readCopy(backup, out, needsRewrite)) return false;
  LOG_ERR("BKS", "%s unreadable; loaded its backup", path.c_str());
  needsRewrite = true;
  return true;
}

bool BookmarkStore::readCopy(const std::string& path, std::vector<Bookmark>& out, bool& needsRewrite) const {
  FsFile f;
  if (!Storage.openFileForRead("BKS", path, f)) {
    LOG_ERR("BKS", "Failed to open bookmark file for read: %s", path.c_str());
    return false;
  }
  const size_t size = f.fileSize();
  const auto data = size <= MAX_FILE_BYTES ? makeUniqueNoThrow<uint8_t[]>(size) : nullptr;
  const bool complete = data && f.read(data.get(), size) == static_cast<int>(size);
  f.close();
  if (!complete) {
    LOG_ERR("BKS", "Failed to read bookmark file (%u bytes): %s", static_cast<unsigned>(size), path.c_str());
    return false;
  }

  size_t pos = 0;
  const auto take = [&](void* dst, const size_t n) {
    if (n > size - pos) return false;
    memcpy(dst, data.get() + pos, n);
    pos += n;
    return true;
  };

  uint8_t version = 0;
  if (!take(&version, sizeof(version)) || (version != LEGACY_VERSION && version != COUNT_U16_VERSION &&
                                           version != PARAGRAPH_ANCHOR_VERSION && version != VERSION)) {
    LOG_ERR("BKS", "Unknown bookmark file version %u: %s", version, path.c_str());
    return false;
  }
  uint16_t count = 0;  // little endian; LEGACY_VERSION stores the low byte only
  if (!take(&count, version == LEGACY_VERSION ? sizeof(uint8_t) : sizeof(count)) || count > MAX_BOOKMARKS) {
    LOG_ERR("BKS", "Bad bookmark count %u, file may be corrupt: %s", count, path.c_str());
    return false;
  }

  std::string_view storedPath;
  for (int i = 0; i < 3; i++) {  // title and author (not validated), then the book's path
    uint32_t len = 0;
    if (!take(&len, sizeof(len)) || len > size - pos) {
      LOG_ERR("BKS", "Bookmark file truncated in its header: %s", path.c_str());
      return false;
    }
    storedPath = {reinterpret_cast<const char*>(data.get() + pos), len};
    pos += len;
  }
  if (storedPath != bookFilePath) {
    LOG_ERR("BKS", "Bookmark file path mismatch, file may belong to a different book: %s", path.c_str());
    return false;
  }

  std::vector<Bookmark> loadedBookmarks;
  loadedBookmarks.reserve(count);
  for (uint16_t i = 0; i < count; i++) {
    Bookmark bm{};
    if (!take(&bm.spineIndex, sizeof(bm.spineIndex)) || !take(&bm.progress, sizeof(bm.progress)) ||
        !take(&bm.timestamp, sizeof(bm.timestamp)) || !take(bm.chapterTitle, sizeof(bm.chapterTitle)) ||
        (version >= PARAGRAPH_ANCHOR_VERSION && !take(&bm.paragraphIndex, sizeof(bm.paragraphIndex))) ||
        (version >= VERSION && !take(bm.snippet, sizeof(bm.snippet)))) {
      LOG_ERR("BKS", "Bookmark file truncated in record %u: %s", i, path.c_str());
      return false;
    }
    bm.chapterTitle[sizeof(bm.chapterTitle) - 1] = '\0';
    bm.snippet[sizeof(bm.snippet) - 1] = '\0';
    loadedBookmarks.push_back(bm);
  }

  // Files from older firmware end here; ours add a CRC-32, then maybe padding.
  const uint32_t actual = uzlib_crc32(data.get(), static_cast<unsigned int>(pos), 0);
  uint32_t stored = 0;
  if (take(&stored, sizeof(stored)) && stored != actual) {
    LOG_ERR("BKS", "Bookmark file failed its CRC: %s", path.c_str());
    return false;
  }

  out = std::move(loadedBookmarks);
  needsRewrite = version != VERSION;
  return true;
}

// Rewrites the backup, then the file, in place, so a power cut always leaves one
// whole copy. Rewriting in place keeps the clusters: no FAT updates per save.
bool BookmarkStore::writeToFile() const {
  const uint16_t count = static_cast<uint16_t>(bookmarks.size());
  size_t size = sizeof(VERSION) + sizeof(count) + sizeof(uint32_t);
  for (const std::string* text : {&bookTitle, &bookAuthor, &bookFilePath}) size += sizeof(uint32_t) + text->size();
  size += bookmarks.size() *
          (sizeof(Bookmark::spineIndex) + sizeof(Bookmark::progress) + sizeof(Bookmark::timestamp) +
           sizeof(Bookmark::chapterTitle) + sizeof(Bookmark::paragraphIndex) + sizeof(Bookmark::snippet));
  const auto data = makeUniqueNoThrow<uint8_t[]>(size);
  if (!data) {
    LOG_ERR("BKS", "OOM: %u bytes to save bookmarks", static_cast<unsigned>(size));
    return false;
  }
  size_t pos = 0;
  const auto put = [&](const void* src, const size_t n) {
    memcpy(data.get() + pos, src, n);
    pos += n;
  };

  put(&VERSION, sizeof(VERSION));
  put(&count, sizeof(count));
  for (const std::string* text : {&bookTitle, &bookAuthor, &bookFilePath}) {
    const uint32_t len = static_cast<uint32_t>(text->size());
    put(&len, sizeof(len));
    put(text->data(), len);
  }
  for (const auto& bm : bookmarks) {
    put(&bm.spineIndex, sizeof(bm.spineIndex));
    put(&bm.progress, sizeof(bm.progress));
    put(&bm.timestamp, sizeof(bm.timestamp));
    put(bm.chapterTitle, sizeof(bm.chapterTitle));
    put(&bm.paragraphIndex, sizeof(bm.paragraphIndex));
    put(bm.snippet, sizeof(bm.snippet));
  }
  const uint32_t crc = uzlib_crc32(data.get(), static_cast<unsigned int>(pos), 0);
  put(&crc, sizeof(crc));

  Storage.mkdir(BOOKMARKS_DIR);
  Storage.mkdir(BOOKMARKS_BACKUP_DIR);
  return writeFileInPlace("BKS", backupStorePath(storeFilePath).c_str(), data.get(), size, true) &&
         writeFileInPlace("BKS", storeFilePath.c_str(), data.get(), size, true);
}

void BookmarkStore::deleteForFilePath(const std::string& filePath, const std::string& bookType) {
  const std::string currentPath = currentStoreFilePathForBook(filePath, bookType);
  const std::string legacyPath = legacyStoreFilePathForBook(filePath, bookType);
  bool deletedAny = false;

  if (Storage.exists(currentPath.c_str())) {
    deletedAny = deleteBookmarkStorePath(currentPath, "canonical") || deletedAny;
  }
  if (legacyPath != currentPath && Storage.exists(legacyPath.c_str())) {
    deletedAny = deleteBookmarkStorePath(legacyPath, "legacy") || deletedAny;
  }

  if (deletedAny) {
  }
}

bool BookmarkStore::migrateForFilePath(const std::string& oldFilePath, const std::string& newFilePath,
                                       const std::string& title, const std::string& author,
                                       const std::string& bookType) {
  if (bookType != "epub" && bookType != "xtc" && bookType != "txt") {
    LOG_ERR("BKS", "Unknown book type for bookmark migration: %s", bookType.c_str());
    return false;
  }
  if (oldFilePath.empty() || newFilePath.empty() || oldFilePath == newFilePath) {
    return true;
  }

  const std::string srcCurrentPath = currentStoreFilePathForBook(oldFilePath, bookType);
  const std::string srcLegacyPath = legacyStoreFilePathForBook(oldFilePath, bookType);
  const std::string dstCurrentPath = currentStoreFilePathForBook(newFilePath, bookType);
  const std::string dstLegacyPath = legacyStoreFilePathForBook(newFilePath, bookType);

  const bool hasSrcCurrent = Storage.exists(srcCurrentPath.c_str());
  const bool hasSrcLegacy = srcLegacyPath != srcCurrentPath && Storage.exists(srcLegacyPath.c_str());
  if (!hasSrcCurrent && !hasSrcLegacy) {
    return true;
  }

  BookmarkStore sourceReader;
  sourceReader.bookFilePath = oldFilePath;
  std::vector<Bookmark> migratedBookmarks;
  bool sourceNeedsRewrite = false;
  bool loadedSourceBookmarks = false;

  if (hasSrcCurrent) {
    bool currentNeedsRewrite = false;
    if (!sourceReader.readFromFile(srcCurrentPath, migratedBookmarks, currentNeedsRewrite)) {
      LOG_ERR("BKS", "Failed to load source bookmark file during path migration: %s", srcCurrentPath.c_str());
      return false;
    }
    sourceNeedsRewrite = currentNeedsRewrite;
    loadedSourceBookmarks = true;
  }

  if (hasSrcLegacy) {
    bool legacyNeedsRewrite = false;
    std::vector<Bookmark> legacyBookmarks;
    if (!sourceReader.readFromFile(srcLegacyPath, legacyBookmarks, legacyNeedsRewrite)) {
      LOG_ERR("BKS", "Failed to load source legacy bookmark file during path migration: %s", srcLegacyPath.c_str());
      return false;
    }
    mergeBookmarks(migratedBookmarks, legacyBookmarks);
    sourceNeedsRewrite = sourceNeedsRewrite || legacyNeedsRewrite;
    loadedSourceBookmarks = true;
  }

  if (!loadedSourceBookmarks) {
    return true;
  }

  BookmarkStore destReader;
  destReader.bookFilePath = newFilePath;
  bool hasDestBookmarks = false;

  if (Storage.exists(dstCurrentPath.c_str())) {
    bool dstNeedsRewrite = false;
    std::vector<Bookmark> existingBookmarks;
    if (!destReader.readFromFile(dstCurrentPath, existingBookmarks, dstNeedsRewrite)) {
      LOG_ERR("BKS", "Failed to load destination bookmark file during path migration: %s", dstCurrentPath.c_str());
      return false;
    }
    mergeBookmarks(existingBookmarks, migratedBookmarks);
    migratedBookmarks = std::move(existingBookmarks);
    hasDestBookmarks = true;
  }

  if (dstLegacyPath != dstCurrentPath && Storage.exists(dstLegacyPath.c_str())) {
    bool dstLegacyNeedsRewrite = false;
    std::vector<Bookmark> existingLegacyBookmarks;
    if (!destReader.readFromFile(dstLegacyPath, existingLegacyBookmarks, dstLegacyNeedsRewrite)) {
      LOG_ERR("BKS", "Failed to load destination legacy bookmark file during path migration: %s",
              dstLegacyPath.c_str());
      return false;
    }
    mergeBookmarks(existingLegacyBookmarks, migratedBookmarks);
    migratedBookmarks = std::move(existingLegacyBookmarks);
    hasDestBookmarks = true;
  }

  BookmarkStore writer;
  writer.bookFilePath = newFilePath;
  writer.bookTitle = title;
  writer.bookAuthor = author;
  writer.storeFilePath = dstCurrentPath;
  writer.bookmarks = std::move(migratedBookmarks);

  if (!writer.bookmarks.empty()) {
    if (!writer.writeToFile()) {
      LOG_ERR("BKS", "Failed to write migrated bookmark file: %s", dstCurrentPath.c_str());
      return false;
    }
  } else if (Storage.exists(dstCurrentPath.c_str()) && !deleteBookmarkStorePath(dstCurrentPath, "empty migrated")) {
    return false;
  }

  if (!deleteBookmarkStorePath(srcCurrentPath, "source")) {
    return false;
  }
  if (srcLegacyPath != srcCurrentPath && !deleteBookmarkStorePath(srcLegacyPath, "source legacy")) {
    return false;
  }
  if (dstLegacyPath != dstCurrentPath && !deleteBookmarkStorePath(dstLegacyPath, "destination legacy")) {
    return false;
  }

  LOG_INF("BKS", "Migrated bookmark path: %s -> %s (%u bookmark(s)%s%s)", oldFilePath.c_str(), newFilePath.c_str(),
          static_cast<unsigned>(writer.bookmarks.size()), hasDestBookmarks ? ", merged with destination" : "",
          sourceNeedsRewrite ? ", normalized format" : "");
  return true;
}

bool BookmarkStore::hasStoredStateForFilePath(const std::string& filePath, const std::string& bookType) {
  const std::string paths[] = {currentStoreFilePathForBook(filePath, bookType),
                               legacyStoreFilePathForBook(filePath, bookType)};
  return std::any_of(std::begin(paths), std::end(paths), [](const std::string& path) {
    return Storage.exists(path.c_str()) || Storage.exists((path + ".rename.bak").c_str());
  });
}

bool BookmarkStore::beginRenameMigration(const std::string& oldFilePath, const std::string& newFilePath,
                                         const std::string& title, const std::string& author,
                                         const std::string& bookType, RenameMigration& migration) {
  migration = {};
  if (bookType != "epub" && bookType != "xtc" && bookType != "txt") {
    LOG_ERR("BKS", "Unknown book type for bookmark rename migration: %s", bookType.c_str());
    return false;
  }
  if (oldFilePath.empty() || newFilePath.empty() || oldFilePath == newFilePath) return true;

  migration.sourceCurrentPath = currentStoreFilePathForBook(oldFilePath, bookType);
  migration.sourceLegacyPath = legacyStoreFilePathForBook(oldFilePath, bookType);
  migration.destinationCurrentPath = currentStoreFilePathForBook(newFilePath, bookType);
  migration.destinationLegacyPath = legacyStoreFilePathForBook(newFilePath, bookType);
  migration.destinationCurrentBackupPath = migration.destinationCurrentPath + ".rename.bak";
  migration.destinationLegacyBackupPath = migration.destinationLegacyPath + ".rename.bak";

  const auto recoverInterruptedDestination = [](const std::string& path, const std::string& backupPath) {
    if (Storage.exists(path.c_str()) || !Storage.exists(backupPath.c_str())) return true;
    if (!Storage.rename(backupPath.c_str(), path.c_str())) {
      LOG_ERR("BKS", "Failed to recover interrupted bookmark rename backup: %s", backupPath.c_str());
      return false;
    }
    LOG_INF("BKS", "Recovered interrupted bookmark rename backup: %s", path.c_str());
    return true;
  };
  if (!recoverInterruptedDestination(migration.destinationCurrentPath, migration.destinationCurrentBackupPath) ||
      (migration.destinationLegacyPath != migration.destinationCurrentPath &&
       !recoverInterruptedDestination(migration.destinationLegacyPath, migration.destinationLegacyBackupPath))) {
    return false;
  }

  const bool hasSrcCurrent = Storage.exists(migration.sourceCurrentPath.c_str());
  const bool hasSrcLegacy =
      migration.sourceLegacyPath != migration.sourceCurrentPath && Storage.exists(migration.sourceLegacyPath.c_str());
  if (!hasSrcCurrent && !hasSrcLegacy) return true;

  if (migration.sourceCurrentPath == migration.destinationCurrentPath ||
      migration.sourceCurrentPath == migration.destinationLegacyPath ||
      migration.sourceLegacyPath == migration.destinationCurrentPath ||
      migration.sourceLegacyPath == migration.destinationLegacyPath) {
    LOG_ERR("BKS", "Bookmark storage hash collision during rename migration");
    return false;
  }

  BookmarkStore sourceReader;
  sourceReader.bookFilePath = oldFilePath;
  std::vector<Bookmark> migratedBookmarks;
  if (hasSrcCurrent) {
    bool needsRewrite = false;
    if (!sourceReader.readFromFile(migration.sourceCurrentPath, migratedBookmarks, needsRewrite)) {
      LOG_ERR("BKS", "Failed to load source bookmarks for rename: %s", migration.sourceCurrentPath.c_str());
      return false;
    }
  }
  if (hasSrcLegacy) {
    bool needsRewrite = false;
    std::vector<Bookmark> legacyBookmarks;
    if (!sourceReader.readFromFile(migration.sourceLegacyPath, legacyBookmarks, needsRewrite)) {
      LOG_ERR("BKS", "Failed to load source legacy bookmarks for rename: %s", migration.sourceLegacyPath.c_str());
      return false;
    }
    mergeBookmarks(migratedBookmarks, legacyBookmarks);
  }

  BookmarkStore destinationReader;
  destinationReader.bookFilePath = newFilePath;
  if (Storage.exists(migration.destinationCurrentPath.c_str())) {
    bool needsRewrite = false;
    std::vector<Bookmark> destinationBookmarks;
    if (!destinationReader.readFromFile(migration.destinationCurrentPath, destinationBookmarks, needsRewrite)) {
      LOG_ERR("BKS", "Failed to load destination bookmarks for rename: %s", migration.destinationCurrentPath.c_str());
      return false;
    }
    mergeBookmarks(destinationBookmarks, migratedBookmarks);
    migratedBookmarks = std::move(destinationBookmarks);
  }
  if (migration.destinationLegacyPath != migration.destinationCurrentPath &&
      Storage.exists(migration.destinationLegacyPath.c_str())) {
    bool needsRewrite = false;
    std::vector<Bookmark> destinationLegacyBookmarks;
    if (!destinationReader.readFromFile(migration.destinationLegacyPath, destinationLegacyBookmarks, needsRewrite)) {
      LOG_ERR("BKS", "Failed to load destination legacy bookmarks for rename: %s",
              migration.destinationLegacyPath.c_str());
      return false;
    }
    mergeBookmarks(destinationLegacyBookmarks, migratedBookmarks);
    migratedBookmarks = std::move(destinationLegacyBookmarks);
  }

  const auto backupDestination = [](const std::string& path, const std::string& backupPath, bool& backedUp) {
    if (!Storage.exists(path.c_str())) return true;
    if (Storage.exists(backupPath.c_str()) && !Storage.remove(backupPath.c_str())) {
      LOG_ERR("BKS", "Failed to remove stale bookmark rename backup: %s", backupPath.c_str());
      return false;
    }
    if (!Storage.rename(path.c_str(), backupPath.c_str())) {
      LOG_ERR("BKS", "Failed to preserve destination bookmarks: %s", path.c_str());
      return false;
    }
    backedUp = true;
    return true;
  };

  migration.active = true;
  if (!backupDestination(migration.destinationCurrentPath, migration.destinationCurrentBackupPath,
                         migration.destinationCurrentBackedUp) ||
      (migration.destinationLegacyPath != migration.destinationCurrentPath &&
       !backupDestination(migration.destinationLegacyPath, migration.destinationLegacyBackupPath,
                          migration.destinationLegacyBackedUp))) {
    rollbackRenameMigration(migration);
    return false;
  }

  BookmarkStore writer;
  writer.bookFilePath = newFilePath;
  writer.bookTitle = title;
  writer.bookAuthor = author;
  writer.storeFilePath = migration.destinationCurrentPath;
  writer.bookmarks = std::move(migratedBookmarks);
  if (!writer.bookmarks.empty() && !writer.writeToFile()) {
    LOG_ERR("BKS", "Failed to write transactional bookmark rename: %s", migration.destinationCurrentPath.c_str());
    rollbackRenameMigration(migration);
    return false;
  }
  return true;
}

bool BookmarkStore::commitRenameMigration(RenameMigration& migration) {
  if (!migration.active) return true;
  bool ok = deleteBookmarkStorePath(migration.sourceCurrentPath, "renamed source");
  if (migration.sourceLegacyPath != migration.sourceCurrentPath) {
    ok = deleteBookmarkStorePath(migration.sourceLegacyPath, "renamed legacy source") && ok;
  }
  if (migration.destinationCurrentBackedUp) {
    ok = deleteBookmarkStorePath(migration.destinationCurrentBackupPath, "rename backup") && ok;
  }
  if (migration.destinationLegacyBackedUp) {
    ok = deleteBookmarkStorePath(migration.destinationLegacyBackupPath, "legacy rename backup") && ok;
  }
  migration.active = false;
  return ok;
}

bool BookmarkStore::rollbackRenameMigration(RenameMigration& migration) {
  if (!migration.active) return true;
  bool ok = deleteBookmarkStorePath(migration.destinationCurrentPath, "rolled-back destination");
  const auto restoreDestination = [](const std::string& backupPath, const std::string& path, const bool backedUp) {
    if (!backedUp) return true;
    if (!Storage.rename(backupPath.c_str(), path.c_str())) {
      LOG_ERR("BKS", "Failed to restore bookmark rename backup: %s", backupPath.c_str());
      return false;
    }
    return true;
  };
  ok = restoreDestination(migration.destinationCurrentBackupPath, migration.destinationCurrentPath,
                          migration.destinationCurrentBackedUp) &&
       ok;
  ok = restoreDestination(migration.destinationLegacyBackupPath, migration.destinationLegacyPath,
                          migration.destinationLegacyBackedUp) &&
       ok;
  if (ok) migration.active = false;
  return ok;
}

bool BookmarkStore::hasAnyBookmarks() {
  if (!Storage.exists(BOOKMARKS_DIR)) return false;
  return !Storage.listFiles(BOOKMARKS_DIR, 1).empty();
}

bool BookmarkStore::getAllBookmarkedBooks(std::vector<BookmarkedBookEntry>& out) {
  if (!Storage.exists(BOOKMARKS_DIR)) return true;

  const auto files = Storage.listFiles(BOOKMARKS_DIR);
  for (const auto& name : files) {
    const std::string fullPath = std::string(BOOKMARKS_DIR) + "/" + name.c_str();

    FsFile f;
    if (!Storage.openFileForRead("BKS", fullPath, f)) continue;

    if (f.available() < static_cast<int>(sizeof(uint8_t))) {
      f.close();
      continue;
    }
    uint8_t version;
    serialization::readPod(f, version);
    if (version != LEGACY_VERSION && version != COUNT_U16_VERSION && version != PARAGRAPH_ANCHOR_VERSION &&
        version != VERSION) {
      LOG_DBG("BKS", "Skipping bookmark file with unknown version: %s", name.c_str());
      f.close();
      continue;
    }

    if (f.available() < static_cast<int>(version == LEGACY_VERSION ? sizeof(uint8_t) : sizeof(uint16_t))) {
      f.close();
      continue;
    }
    uint16_t count = 0;
    if (!readBookmarkCount(f, version, count)) {
      f.close();
      continue;
    }

    // Reads a length-prefixed string, returning false if the file is truncated.
    auto readCheckedString = [&f](std::string& s) -> bool {
      uint32_t len;
      if (f.available() < static_cast<int>(sizeof(len))) return false;
      serialization::readPod(f, len);
      if (f.available() < static_cast<int>(len)) return false;
      s.resize(len);
      f.read(reinterpret_cast<uint8_t*>(&s[0]), len);
      return true;
    };

    std::string title, author, path;
    if (!readCheckedString(title) || !readCheckedString(author) || !readCheckedString(path)) {
      f.close();
      continue;
    }
    f.close();

    std::string bookType = "epub";
    const std::string nameStr = name.c_str();
    size_t underscorePos = nameStr.find('_');
    if (underscorePos != std::string::npos) {
      bookType = nameStr.substr(0, underscorePos);
    }

    if (path.empty() || count == 0) continue;
    if (!Storage.exists(path.c_str())) {
      if (bookType != "epub") continue;

      std::string movedPath;
      if (!resolveMovedToReadDestinationPath(path, movedPath)) {
        continue;
      }
      if (!BookmarkStore::migrateForFilePath(path, movedPath, title, author, bookType)) {
        continue;
      }
      path = std::move(movedPath);
    }

    auto existing = std::find_if(out.begin(), out.end(), [&](const BookmarkedBookEntry& entry) {
      return entry.bookPath == path && entry.bookType == bookType;
    });
    if (existing != out.end()) {
      existing->count = std::max(existing->count, count);
      if (existing->bookTitle.empty()) existing->bookTitle = title;
      if (existing->bookAuthor.empty()) existing->bookAuthor = author;
      continue;
    }

    out.push_back({std::move(title), std::move(author), std::move(path), std::move(bookType), count});
  }

  return true;
}
