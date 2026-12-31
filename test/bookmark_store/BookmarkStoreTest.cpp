#include <HalStorage.h>
#include <uzlib.h>

#include <cassert>
#include <cstdio>
#include <string>

#include "BookmarkStore.h"

namespace {
constexpr char BOOK[] = "/Books/a.epub";

std::string storePath(const char* folder) {
  return std::string("/.crossdink/") + folder + "/epub_" + std::to_string(uzlib_crc32(BOOK, sizeof(BOOK) - 1, 0)) +
         ".bin";
}
const std::string MAIN = storePath("bookmarks");
const std::string BACKUP = storePath("bookmarks_backup");

size_t load() {
  BOOKMARKS.unload();
  BOOKMARKS.loadForBook(BOOK, "Title", "Author", "epub");
  return BOOKMARKS.getBookmarks().size();
}

void add(const uint16_t spine) {
  BOOKMARKS.addBookmark(spine, 0.5f, 10, "Chapter", 3, "Snippet");
  BOOKMARKS.saveToFile();
}

void start(const int count) {
  BOOKMARKS.unload();
  fake::reset();
  load();
  for (int i = 0; i < count; i++) add(static_cast<uint16_t>(i));
}

void testRoundTripAndShorterSave() {
  start(3);
  assert(load() == 3);
  BOOKMARKS.removeBookmarkForPage(2, 0.5f, 10);
  BOOKMARKS.saveToFile();
  assert(load() == 2);  // the shorter save is padded, not truncated
  const Bookmark& bookmark = BOOKMARKS.getBookmarks()[1];
  assert(bookmark.spineIndex == 1 && bookmark.paragraphIndex == 3);
  assert(std::string(bookmark.chapterTitle) == "Chapter" && std::string(bookmark.snippet) == "Snippet");
}

void testTornFileLoadsBackup() {
  for (const bool emptied : {false, true}) {
    start(2);
    auto& bytes = fake::files[MAIN]->bytes;
    if (emptied) {
      bytes.clear();
    } else {
      bytes[bytes.size() - 20] ^= 0xFF;  // inside a snippet: only the CRC notices
    }
    assert(load() == 2);
    assert(fake::files[MAIN]->bytes == fake::files[BACKUP]->bytes);  // rewritten
  }
}

void testTornBackupKeepsFile() {
  start(2);
  fake::failWritePath = BACKUP;
  add(7);  // stops at the backup, so the file still holds the last save
  fake::files[BACKUP]->bytes.clear();
  BookmarkStore reader;
  assert(reader.loadForBook(BOOK, "Title", "Author", "epub") && reader.getBookmarks().size() == 2);
}

void testFirstSaveCutShortKeepsTheFile() {
  start(0);
  fake::failWritePath = BACKUP;
  add(7);
  fake::failWritePath.clear();
  assert(load() == 1);
}

void testListReadsTheBackupOfAnEmptyFile() {
  start(2);
  fake::files[BOOK];  // the list skips books that are gone
  fake::files[MAIN]->bytes.clear();
  std::vector<BookmarkedBookEntry> books;
  assert(BookmarkStore::getAllBookmarkedBooks(books));
  assert(books.size() == 1 && books[0].bookPath == BOOK && books[0].bookTitle == "Title" && books[0].count == 2);
}

void testFileWithoutCrcLoads() {
  start(2);
  auto& bytes = fake::files[MAIN]->bytes;
  bytes.resize(bytes.size() - 4);  // as older firmware writes it
  fake::files.erase(BACKUP);
  assert(load() == 2);
}

void testRemovingAllDeletesBothCopies() {
  start(1);
  assert(fake::files.count(MAIN) && fake::files.count(BACKUP));
  BOOKMARKS.removeBookmarkForPage(0, 0.5f, 10);
  BOOKMARKS.saveToFile();
  assert(!fake::files.count(MAIN) && !fake::files.count(BACKUP));
  assert(load() == 0);
}

void testHasAnyBookmarksNeedsAFile() {
  fake::reset();
  assert(!BookmarkStore::hasAnyBookmarks());  // no folder
  Storage.mkdir("/.crossdink/bookmarks");
  assert(!BookmarkStore::hasAnyBookmarks());
  Storage.mkdir("/.crossdink/bookmarks/a");
  assert(!BookmarkStore::hasAnyBookmarks());
  fake::add("/.crossdink/bookmarks/b.bin");
  assert(BookmarkStore::hasAnyBookmarks());
}
}  // namespace

int main() {
  testRoundTripAndShorterSave();
  testTornFileLoadsBackup();
  testTornBackupKeepsFile();
  testFirstSaveCutShortKeepsTheFile();
  testListReadsTheBackupOfAnEmptyFile();
  testFileWithoutCrcLoads();
  testRemovingAllDeletesBothCopies();
  testHasAnyBookmarksNeedsAFile();
  puts("BookmarkStore tests passed");
}
