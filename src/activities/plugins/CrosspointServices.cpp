#if CROSSPOINT_DESSEN_APPS
#include "CrosspointServices.h"

#include <BmpToBmpConverter.h>
#include <BookKey.h>
#include <CrossDinkHalFrontlight.h>
#include <Crypto.h>  // freeink::content::Crypto, RsaKeyPairDer
#include <DeviceSecret.h>
#include <DownloadFileSwap.h>
#include <Epub.h>
#include <FreeInkUICore.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <JpegToBmpConverter.h>
#include <LibraryBuilder.h>
#include <LibraryFileTypes.h>
#include <LibraryIndexFile.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <TrustedTime.h>
#include <Utf8.h>
#include <WiFi.h>
#include <WolfsslCrypto.h>
#include <sdk/dessen_abi.h>
#include <strings.h>
#include <time.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iterator>
#include <string_view>
#include <utility>

#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/home/RecentBookProgress.h"
#include "activities/reader/KOSyncAuto.h"
#include "components/UITheme.h"
#include "components/icons/cover.h"
#include "network/HttpDownloader.h"
#include "network/WifiBackgroundJoin.h"
#include "network/WifiUtils.h"
#include "util/BookCacheUtils.h"
#include "util/DessenPathPolicy.h"
#include "util/EpubDisplayProgress.h"
#include "util/LocalClock.h"
#include "util/PluginHttp.h"
#if CROSSDINK_GOODIES
#include "activities/goodies/GoodiesActivity.h"
#endif

using freeink::content::RsaKeyPairDer;
using freeink::content::WolfsslCrypto;

namespace {
constexpr size_t MAX_REQUEST_HEAD = 1026;  // binding's encoded request + NUL terminators
constexpr size_t MAX_REQUEST_BODY = 8 * 1024;
constexpr size_t MAX_RESPONSE_BODY = 8 * 1024;
constexpr size_t MAX_DOWNLOAD = 32 * 1024 * 1024;
constexpr size_t MAX_KEYBOARD_TEXT = 1024;

// Validates PKCS#7 padding. Plaintext length, or -1 on bad padding.
int pkcs7Strip(const uint8_t* buf, uint32_t len) {
  if (len == 0 || (len & 15)) return -1;
  const uint8_t pad = buf[len - 1];
  if (pad < 1 || pad > 16 || pad > len) return -1;
  for (uint32_t i = 0; i < pad; i++)
    if (buf[len - 1 - i] != pad) return -1;
  return static_cast<int>(len - pad);
}

// The headers the binding laid out after a request's URL: "name\0value\0"
// pairs, ending at an empty name.
std::vector<HttpDownloader::Header> headersAfter(const char* name) {
  std::vector<HttpDownloader::Header> headers;
  while (*name) {
    const char* value = name + strlen(name) + 1;
    headers.emplace_back(name, value);
    name = value + strlen(value) + 1;
  }
  return headers;
}

// A book the app wrote or replaced: drop its stale cache and list it.
void noteChangedFile(const std::string& path) {
  if (!library::fileTypeFor(path)) return;
  clearBookCache(path);
  library::invalidateLibraryIndex();
}

// Swaps a finished `<path>.part` in, or removes it when it is not complete.
bool publishPart(const std::string& path, const bool complete) {
  if (complete && DownloadFileSwap::publish(path)) {
    noteChangedFile(path);
    return true;
  }
  Storage.remove((path + ".part").c_str());
  return false;
}

// A book's % as Home shows it: an EPUB's saved %, which needs no book metadata, rounded the
// same way. -1 when there is none.
int shelfPercent(const RecentBook& book) {
  const float percent = FsHelpers::hasEpubExtension(book.path) ? RecentBookProgress::loadCachedEpubPercent(book)
                                                               : RecentBookProgress::loadPercent(book);
  return percent < 0.0f ? -1 : EpubDisplayProgress::wholePercent(percent);
}

// Appends "path\ttitle\tauthor\tpercent\n" at out + used. False when it does not fit.
bool appendShelfRow(char* out, const uint32_t cap, uint32_t& used, const std::string& path, const std::string& title,
                    const std::string& author, const int percent) {
  constexpr size_t TEXT_MAX = 200;  // what Dessen's text calls accept
  char number[8];
  const int digits = snprintf(number, sizeof number, "\t%d\n", percent);
  const auto text = [](const std::string& field) {
    if (field.size() <= TEXT_MAX) return std::string_view(field);
    return std::string_view(field).substr(0, utf8SafeTruncateBuffer(field.data(), TEXT_MAX));
  };
  const std::string_view titleText = text(title), authorText = text(author);
  if (path.size() + titleText.size() + authorText.size() + 2 + digits > cap - used) return false;
  char* pos = std::copy(path.begin(), path.end(), out + used);
  for (const std::string_view field : {titleText, authorText}) {
    *pos++ = '\t';
    pos = std::transform(field.begin(), field.end(), pos,
                         [](const char c) { return static_cast<uint8_t>(c) < 0x20 || c == 0x7f ? ' ' : c; });
  }
  pos = std::copy(number, number + digits, pos);
  used = static_cast<uint32_t>(pos - out);
  return true;
}

// bookCover's bitmap header: u16 width, u16 height, then w x h bits set to white.
// Returns its size, or an error when it does not fit.
int startCover(uint8_t* out, const uint32_t cap, const int w, const int h) {
  const uint32_t size = 4 + static_cast<uint32_t>((w + 7) / 8 * h);
  if (size > cap) return DSN_ERR_TOO_BIG;
  const uint8_t header[4] = {static_cast<uint8_t>(w), static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(h),
                             static_cast<uint8_t>(h >> 8)};
  memcpy(out, header, sizeof header);
  memset(out + 4, 0, size - 4);
  return static_cast<int>(size);
}

// The firmware's fallback cover: a white band with the book icon over a black body.
int placeholderCover(uint8_t* out, const uint32_t cap, const int h) {
  constexpr int ICON = 32;
  const int w = h * 3 / 5, stride = (w + 7) / 8, top = h / 3;
  const int size = startCover(out, cap, w, h);
  if (size < 0) return size;
  uint8_t* const bits = out + 4;
  const auto ink = [bits, stride](const int x, const int y) { bits[y * stride + x / 8] |= 0x80 >> (x % 8); };
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if (y >= top || y == 0 || y == h - 1 || x == 0 || x == w - 1) ink(x, y);
  if (w < ICON + 4 || top < ICON + 4) return size;
  for (int y = 0; y < ICON; y++)
    for (int x = 0; x < ICON; x++)
      if (!(CoverIcon[y * (ICON / 8) + x / 8] & (0x80 >> (x % 8)))) ink((w - ICON) / 2 + x, (top - ICON) / 2 + y);
  return size;
}
}  // namespace

// recentShelf's rows, read once per app launch: the opened books, then the
// Library's newest first without those.
struct CrosspointServices::Shelf {
  std::vector<RecentBook> opened;
  library::LibraryIndexFile index;
  std::vector<uint16_t> hidden;  // newest-first Library rows of the opened books, ascending

  bool load(const std::string& appDir) {
    const auto& stored = RECENT_BOOKS.getBooks();
    opened.reserve(stored.size());
    hidden.reserve(stored.size());
    std::copy_if(stored.begin(), stored.end(), std::back_inserter(opened), [&appDir](const RecentBook& book) {
      return dessenpath::allowed(book.path.c_str(), appDir, false, DSN_BOOK_PATH_MAX) &&
             !RecentBooksStore::isMissing(book);
    });
    if (!index.open(library::libraryIndexPath())) return !Storage.exists(library::libraryIndexPath());
    index.loadIntoMemory();  // else it reads from the card
    constexpr size_t BATCH = 8;
    for (size_t first = 0; first < opened.size(); first += BATCH) {
      const size_t count = std::min(BATCH, opened.size() - first);
      library::BookIdentity books[BATCH];
      uint16_t rows[BATCH];
      for (size_t i = 0; i < count; i++) {
        const std::string& path = opened[first + i].path;
        books[i] = {library::clixPathHash(path.data(), path.size()), 0};
      }
      if (!index.recentRowsFor(books, count, rows)) return false;
      for (size_t i = 0; i < count; i++)
        if (rows[i] < index.bookCount()) hidden.push_back(index.bookCount() - 1 - rows[i]);
    }
    std::sort(hidden.begin(), hidden.end());
    return true;
  }
};

CrosspointServices::CrosspointServices(std::string appName, std::string appDir, GfxRenderer& renderer,
                                       MappedInputManager& input)
    : appName_(std::move(appName)),
      appDir_(std::move(appDir)),
      renderer_(renderer),
      input_(input),
      crypto_(makeUniqueNoThrow<WolfsslCrypto>()) {}
CrosspointServices::~CrosspointServices() = default;

// ---- core ----
uint32_t CrosspointServices::timeNow() { return static_cast<uint32_t>(trustedtime::trustedNow()); }

// Local time, 8 bytes LE: u16 year, u8 month, day, hour, min, sec, wday.
int CrosspointServices::clock(uint8_t* out) {
  const int64_t now = trustedtime::trustedNow();
  if (!now) return DSN_ERR_UNAVAILABLE;
  const time_t local = static_cast<time_t>(now + (static_cast<int>(LocalClock::currentOffsetQ()) - 48) * 900);
  struct tm t{};
  if (!gmtime_r(&local, &t)) return DSN_ERR_UNAVAILABLE;
  const uint16_t year = static_cast<uint16_t>(t.tm_year + 1900);
  out[0] = static_cast<uint8_t>(year & 0xff);
  out[1] = static_cast<uint8_t>(year >> 8);
  out[2] = static_cast<uint8_t>(t.tm_mon + 1);
  out[3] = static_cast<uint8_t>(t.tm_mday);
  out[4] = static_cast<uint8_t>(t.tm_hour);
  out[5] = static_cast<uint8_t>(t.tm_min);
  out[6] = static_cast<uint8_t>(t.tm_sec);
  out[7] = static_cast<uint8_t>(t.tm_wday);
  return 0;
}

bool CrosspointServices::randomBytes(uint8_t* out, uint32_t n) {
  crypto_->randomBytes(out, n);
  return true;
}

// Per-app device id = hex(sha256(deviceSecret || appName)) — matches the web
// status route, and is unlinkable across apps.
int CrosspointServices::deviceId(char* out, uint32_t cap) {
  uint8_t secret[32];
  if (!deviceSecret(secret)) return DSN_ERR_UNAVAILABLE;
  uint8_t input[32 + 64];
  memcpy(input, secret, 32);
  size_t nameLen;
  if (appName_.size() > 64) {
    // Fold a long name to its full-name digest so names sharing the first 64
    // bytes still get distinct ids (plain truncation would collide them).
    crypto_->sha256(reinterpret_cast<const uint8_t*>(appName_.data()), appName_.size(), input + 32);
    nameLen = 32;
  } else {
    memcpy(input + 32, appName_.data(), appName_.size());
    nameLen = appName_.size();
  }
  uint8_t digest[32];
  crypto_->sha256(input, 32 + nameLen, digest);
  if (65 > cap) return DSN_ERR_TOO_BIG;
  for (size_t i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", digest[i]);
  return 64;
}

int CrosspointServices::locale(char* out, uint32_t cap) {
  const char* code = I18N.getCode();
  const size_t n = strlen(code);
  if (n + 1 > cap) return DSN_ERR_TOO_BIG;
  memcpy(out, code, n + 1);
  for (char* c = out; *c && *c != '-'; c++) *c = static_cast<char>(tolower(*c));  // "EN" is "en" to an app
  return static_cast<int>(n);
}

// ---- storage ----
// The binding checks the basic path grammar; every path also passes the FAT and
// protected-path policy before it reaches storage.
int CrosspointServices::fsRead(const char* path, uint8_t* out, uint32_t cap) {
  if (strcmp(path, DessenReadingStats::PATH) == 0) return readingStats_.read(out, cap);
  if (!dessenpath::allowed(path, appDir_, false)) return DSN_ERR_DENIED;
  HalFile f;
  if (!Storage.openFileForReadIfPresent("DSN", path, f)) return DSN_ERR_IO;
  const size_t size = f.fileSize();
  if (f.isDirectory() || size > cap) {
    f.close();
    return DSN_ERR_TOO_BIG;
  }
  const int got = f.read(out, size);
  f.close();
  return got == static_cast<int>(size) ? got : DSN_ERR_IO;
}

int CrosspointServices::fsReadAt(const char* path, uint32_t offset, uint8_t* out, uint32_t cap) {
  if (!dessenpath::allowed(path, appDir_, false)) return DSN_ERR_DENIED;
  HalFile f;
  if (!Storage.openFileForReadIfPresent("DSN", path, f)) return DSN_ERR_IO;
  int got = 0;
  if (!f.isDirectory() && offset < f.fileSize()) got = f.seek(offset) ? f.read(out, cap) : -1;
  f.close();
  return got < 0 ? DSN_ERR_IO : got;
}

int CrosspointServices::fsWrite(const char* path, const uint8_t* data, uint32_t n) {
  if (!dessenpath::allowed(path, appDir_, true)) return DSN_ERR_DENIED;
  const std::string dest(path);
  HalFile file;
  if (!Storage.openFileForWrite("DSN", dest + ".part", file)) return DSN_ERR_IO;
  const bool wrote = file.write(data, n) == n;
  const bool closed = file.close();
  return publishPart(dest, wrote && closed) ? 0 : DSN_ERR_IO;
}

int CrosspointServices::fsList(const char* path, char* out, uint32_t cap) {
  if (!dessenpath::allowed(path, appDir_, false)) return DSN_ERR_DENIED;
  HalFile dir = Storage.open(path);
  if (!dir || !dir.isDirectory()) {
    dir.close();
    return DSN_ERR_IO;
  }
  const std::string prefix = strcmp(path, "/") == 0 ? "/" : std::string(path) + "/";
  uint32_t used = 0;
  int error = 0;
  for (HalFile e = dir.openNextFile(); e; e = dir.openNextFile()) {
    char name[257];
    size_t len = e.getName(name, sizeof name - 1);
    const bool isDirectory = e.isDirectory();
    e.close();
    if (len == 0 || !dessenpath::allowed((prefix + name).c_str(), appDir_, false)) continue;
    if (isDirectory) name[len++] = '/';
    name[len++] = '\n';
    if (len > cap - used) {
      error = DSN_ERR_TOO_BIG;
      break;
    }
    memcpy(out + used, name, len);
    used += len;
  }
  if (!error && dir.iterationFailed()) error = DSN_ERR_IO;
  dir.close();
  return error ? error : static_cast<int>(used);
}

int CrosspointServices::fsDelete(const char* path) {
  if (!dessenpath::allowed(path, appDir_, true)) return DSN_ERR_DENIED;
  if (!Storage.remove(path)) return DSN_ERR_IO;
  if (library::fileTypeFor(path)) library::invalidateLibraryIndex();
  return 0;
}

int CrosspointServices::fsAppDir(char* out, uint32_t cap) {
  if (appDir_.size() + 1 > cap) return DSN_ERR_TOO_BIG;
  memcpy(out, appDir_.c_str(), appDir_.size() + 1);
  return static_cast<int>(appDir_.size());
}

int CrosspointServices::keystore(const char* path, const uint8_t* key, uint32_t n, uint32_t expires) {
  if (!dessenpath::allowed(path, appDir_, true)) return DSN_ERR_DENIED;
  return bookkey::write(path, key, n, expires) ? 0 : DSN_ERR_IO;
}

// A JPEG, PNG or BMP made a BMP `height` pixels high by the converters Home makes its cover
// thumbnails with. The whole picture is kept, so its width follows its shape.
int CrosspointServices::imageConvert(const char* src, const char* dest, uint32_t height) {
  if (!dessenpath::allowed(src, appDir_, false) || !dessenpath::allowed(dest, appDir_, true)) return DSN_ERR_DENIED;
  // The range apps are promised (Dessen's image_convert). The converters work a row at a time, so
  // their memory follows the widths (source and output, each at most this), not the height.
  constexpr int MAX_SIDE = 2048;
  if (height < 2 || height > MAX_SIDE) return DSN_ERR_INVALID;
  const std::string target(dest);
  HalFile in, out;
  if (!Storage.openFileForReadIfPresent("DSN", src, in)) return DSN_ERR_IO;
  if (!Storage.openFileForWrite("DSN", target + ".part", out)) {
    in.close();
    return DSN_ERR_IO;
  }
  const std::string_view path(src);
  const int size = static_cast<int>(height);
  bool ok = false;
  if (FsHelpers::hasJpgExtension(path))
    ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(in, out, MAX_SIDE, size, false, MonoDither::Atkinson,
                                                             /*crop=*/false);
  else if (FsHelpers::hasPngExtension(path))
    ok = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(in, out, MAX_SIDE, size, false, MonoDither::Atkinson,
                                                           /*crop=*/false);
  else if (FsHelpers::hasBmpExtension(path))
    ok = BmpToBmpConverter::bmpFileToBmpStream(in, out, MAX_SIDE, size, /*crop=*/false, /*imageLevels=*/false);
  in.close();
  const bool closed = out.close();
  return publishPart(target, ok && closed) ? 0 : DSN_ERR_FORMAT;
}

// ---- launcher / home ----
int CrosspointServices::recents(char* out, uint32_t cap) {
  uint32_t used = 0;
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) {
    if (!dessenpath::allowed(book.path.c_str(), appDir_, false, DSN_BOOK_PATH_MAX)) continue;
    if (!appendShelfRow(out, cap, used, book.path, book.title, book.author, shelfPercent(book))) return DSN_ERR_TOO_BIG;
  }
  return static_cast<int>(used);
}

int CrosspointServices::recentShelf(uint32_t first, uint32_t count, char* out, uint32_t cap) {
  if (count > DSN_SHELF_PAGE_MAX) return DSN_ERR_INVALID;
  if (!shelf_) {
    auto shelf = makeUniqueNoThrow<Shelf>();
    if (!shelf || !shelf->load(appDir_)) return DSN_ERR_IO;
    shelf_ = std::move(shelf);
  }
  uint32_t used = 0;
  for (; count && first < shelf_->opened.size(); first++, count--) {
    const RecentBook& book = shelf_->opened[first];
    if (!appendShelfRow(out, cap, used, book.path, book.title, book.author, -1))
      return used ? static_cast<int>(used) : DSN_ERR_TOO_BIG;
  }
  if (!count) return static_cast<int>(used);

  library::LibraryIndexFile& index = shelf_->index;
  uint32_t row = first - shelf_->opened.size();
  // cppcheck-suppress useStlAlgorithm ; each step compares against the row so far
  for (const uint16_t hidden : shelf_->hidden) row += hidden <= row;
  std::string path, title, author;
  for (; count && row < index.bookCount(); row++) {
    if (std::binary_search(shelf_->hidden.begin(), shelf_->hidden.end(), row)) continue;
    count--;
    library::ClixRecord record{};
    const uint16_t ordinal = index.ordinalForRow(library::SortOrder::RecentDesc, static_cast<uint16_t>(row));
    const bool read = index.readRecord(ordinal, record) && index.readPath(record, path) &&
                      index.readDisplayText(record, title, author);
    if (index.ioFailed()) return DSN_ERR_IO;
    bool fits;
    if (read && dessenpath::allowed(path.c_str(), appDir_, false, DSN_BOOK_PATH_MAX)) {
      fits = appendShelfRow(out, cap, used, path, title, author, -1);
    } else {
      fits = used < cap;  // an unreadable row is a blank line
      if (fits) out[used++] = '\n';
    }
    if (!fits) return used ? static_cast<int>(used) : DSN_ERR_TOO_BIG;
  }
  return static_cast<int>(used);
}

int CrosspointServices::bookProgress(const char* path) {
  if (!dessenpath::allowed(path, appDir_, false, DSN_BOOK_PATH_MAX)) return -1;
  RecentBook book;
  book.path = path;
  return shelfPercent(book);
}

// The book's cover from the thumbnail cache, made on first use (slow), dithered
// to 1 bit. A book without a usable cover gets the placeholder.
int CrosspointServices::bookCover(const char* path, uint32_t height, uint8_t* out, uint32_t cap) {
  if (!dessenpath::allowed(path, appDir_, false, DSN_BOOK_PATH_MAX)) return DSN_ERR_INVALID;
  if (height < 16 || height > 512) return DSN_ERR_INVALID;
  const int size = static_cast<int>(height);
  if (!FsHelpers::hasEpubExtension(std::string_view(path))) return placeholderCover(out, cap, size);
  Epub epub(path, "/.crossdink");
  const std::string thumb = epub.getThumbBmpPath(0, size);
  if (!Storage.exists(thumb.c_str()) && !(epub.load(false, true) && epub.generateThumbBmp(0, size)))
    return placeholderCover(out, cap, size);
  HalFile file;
  if (!Storage.openFileForRead("DSN", thumb, file)) return placeholderCover(out, cap, size);
  Bitmap image(file);
  const bool header = image.parseHeaders() == BmpReaderError::Ok;
  const int w = image.getWidth(), h = image.getHeight();
  if (!header || w <= 0 || h <= 0 || w > 512 || h > 512) return placeholderCover(out, cap, size);
  const int bytes = startCover(out, cap, w, h);
  if (bytes < 0) return bytes;
  static constexpr uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  auto gray = makeUniqueNoThrow<uint8_t[]>(w);
  auto rowBuffer = makeUniqueNoThrow<uint8_t[]>(image.getRowBytes());
  if (!gray || !rowBuffer) return DSN_ERR_IO;
  for (int y = 0; y < h; y++) {
    if (image.readRowGray(y, gray.get(), rowBuffer.get()) != BmpReaderError::Ok)
      return placeholderCover(out, cap, size);
    uint8_t* const bits = out + 4 + (w + 7) / 8 * y;
    for (int x = 0; x < w; x++)
      if (gray[x] < BAYER[y % 4][x % 4] * 16 + 8) bits[x / 8] |= 0x80 >> (x % 8);
  }
  return bytes;
}

// ---- crypto ----
int CrosspointServices::hash(int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) {
  if (algo == DSN_HASH_SHA1) {
    if (cap < 20) return DSN_ERR_TOO_BIG;
    crypto_->sha1(data, n, out);
    return 20;
  }
  if (algo == DSN_HASH_SHA256) {
    if (cap < 32) return DSN_ERR_TOO_BIG;
    crypto_->sha256(data, n, out);
    return 32;
  }
  return DSN_ERR_INVALID;
}

int CrosspointServices::aesCbc(int flags, const uint8_t* keyiv, const uint8_t* data, uint32_t n, uint8_t* out,
                               uint32_t cap) {
  const uint8_t* key = keyiv;
  const uint8_t* iv = keyiv + 16;
  const bool enc = flags & DSN_AES_ENCRYPT;
  const bool pad = !(flags & DSN_AES_NOPAD);
  if (enc) {
    // Build the (optionally padded) plaintext, then raw-encrypt in place.
    uint32_t len = n;
    if (pad) len = (n & ~15u) + 16;  // PKCS#7 always adds a full block when aligned
    if (len > cap) return DSN_ERR_TOO_BIG;
    if (out != data) memcpy(out, data, n);
    if (pad) memset(out + n, static_cast<uint8_t>(len - n), len - n);
    return crypto_->aes128CbcEncrypt(key, iv, out, len, out) ? static_cast<int>(len) : DSN_ERR_INVALID;
  }
  if (n > cap) return DSN_ERR_TOO_BIG;
  if (!crypto_->aes128CbcDecrypt(key, iv, data, n, out)) return DSN_ERR_INVALID;
  if (!pad) return static_cast<int>(n);
  const int stripped = pkcs7Strip(out, n);
  return stripped < 0 ? DSN_ERR_INVALID : stripped;
}

int CrosspointServices::rsaEncrypt(const uint8_t* cert, uint32_t cn, const uint8_t* data, uint32_t n, uint8_t* out,
                                   uint32_t cap) {
  size_t outLen = 0;
  if (!crypto_->rsaPublicEncrypt(cert, cn, data, n, out, cap, &outLen)) return DSN_ERR_INVALID;
  return static_cast<int>(outLen);
}

int CrosspointServices::rsaDecrypt(int flags, const uint8_t* priv, uint32_t pn, const uint8_t* data, uint32_t n,
                                   uint8_t* out, uint32_t cap) {
  uint8_t block[256];
  const int32_t blockLen = crypto_->rsaPrivateRaw(priv, pn, data, n, block, sizeof block);
  if (blockLen <= 0) return DSN_ERR_INVALID;
  if (flags & DSN_RSA_RAW) {
    if (static_cast<uint32_t>(blockLen) > cap) return DSN_ERR_TOO_BIG;
    memcpy(out, block, blockLen);
    return blockLen;
  }
  // Strip PKCS#1 v1.5 type-2: 00 02 <nonzero padding>=8 00 <message>.
  if (blockLen < 11 || block[0] != 0x00 || block[1] != 0x02) return DSN_ERR_INVALID;
  int sep = -1;
  for (int i = 2; i < blockLen; i++)
    if (block[i] == 0x00) {
      sep = i;
      break;
    }
  if (sep < 10) return DSN_ERR_INVALID;  // need >= 8 padding bytes
  const uint32_t msgLen = blockLen - sep - 1;
  if (msgLen > cap) return DSN_ERR_TOO_BIG;
  memcpy(out, block + sep + 1, msgLen);
  return static_cast<int>(msgLen);
}

int CrosspointServices::rsaSign(int algo, const uint8_t* priv, uint32_t pn, const uint8_t* digest, uint32_t dn,
                                uint8_t* out, uint32_t cap) {
  // The firmware primitive signs a 20-byte (SHA-1) digest, PKCS#1 v1.5, no
  // DigestInfo, into a 128-byte (1024-bit) signature — exactly the one case the
  // first consumer needs. Other hash/DigestInfo combinations are not provided.
  if ((algo & 0x7f) != DSN_HASH_SHA1 || !(algo & DSN_SIGN_NODIGESTINFO)) return DSN_ERR_INVALID;
  if (dn != 20 || cap < 128) return DSN_ERR_TOO_BIG;
  return crypto_->rsaPrivateSignRaw(priv, pn, digest, out) ? 128 : DSN_ERR_INVALID;
}

int CrosspointServices::pkcs12Parse(const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) {
  std::vector<uint8_t> key, cert;
  if (!crypto_->pkcs12Extract(p12, n, pass, &key, &cert)) return DSN_ERR_INVALID;
  if (key.size() >= 0x10000) return DSN_ERR_INVALID;
  const size_t total = 2 + key.size() + cert.size();
  if (total > cap) return DSN_ERR_TOO_BIG;
  out[0] = (key.size() >> 8) & 0xff;
  out[1] = key.size() & 0xff;
  memcpy(out + 2, key.data(), key.size());
  memcpy(out + 2 + key.size(), cert.data(), cert.size());
  return static_cast<int>(total);
}

// ---- board ----
// For this session only: the saved light settings stay as the user set them.
int CrosspointServices::backlightSet(int brightness, int warm) {
  if (!Frontlight.present()) return DSN_ERR_UNAVAILABLE;
  if (brightness >= 0) Frontlight.setBrightness(static_cast<uint8_t>(brightness > 100 ? 100 : brightness));
  if (warm >= 0 && Frontlight.hasColorTemperature())
    Frontlight.setWarmth(static_cast<uint8_t>(warm > 100 ? 100 : warm));
  return 0;
}

int CrosspointServices::backlightGet() {
  if (!Frontlight.present()) return DSN_ERR_UNAVAILABLE;
  const int brightness = Frontlight.brightness();
  if (!Frontlight.hasColorTemperature()) return brightness;
  return brightness | (Frontlight.warmth() << 8);
}

int CrosspointServices::battery() {
  const uint16_t pct = powerManager.getBatteryPercentage();
  if (pct > 100) return DSN_ERR_UNAVAILABLE;
  // Second byte: power state, from the signal the status bar's bolt uses.
  const uint8_t state = !gpio.isUsbConnected() ? DSN_PWR_BATTERY : pct >= 100 ? DSN_PWR_FULL : DSN_PWR_CHARGING;
  return pct | state << 8;
}

// ---- async: queue on the render task, execute on the loop task ----
int CrosspointServices::start(const Op op) {
  pending_ = op;
  done_ = false;
  return dessen::kPending;
}

int CrosspointServices::wifiConnectStart() { return start(Op::WifiStart); }

int CrosspointServices::netStart(const char* request, uint32_t len, const uint8_t* body, uint32_t bn, uint8_t* resp,
                                 uint32_t cap) {
  if (len > MAX_REQUEST_HEAD || bn > MAX_REQUEST_BODY || cap < 4) return DSN_ERR_TOO_BIG;
  text_.assign(request, len);
  body_ = body;
  bodySize_ = bn;
  out_ = resp;
  outCap_ = cap;
  return start(Op::Net);
}

int CrosspointServices::fetchStart(const char* request, uint32_t len, const char* dest) {
  if (!dessenpath::allowed(dest, appDir_, true)) return DSN_ERR_DENIED;
  if (len > MAX_REQUEST_HEAD) return DSN_ERR_TOO_BIG;
  text_.assign(request, len);
  dest_ = dest;
  return start(Op::Fetch);
}

int CrosspointServices::keygenStart(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) {
  if (bits != 1024) return DSN_ERR_INVALID;  // the only size the firmware generates
  out_ = pub;
  outCap_ = pubCap;
  priv_ = priv;
  privCap_ = privCap;
  return start(Op::Keygen);
}

int CrosspointServices::textInputStart(const char* prompt, char* out, uint32_t cap) {
  if (strlen(prompt) > 128 || cap > MAX_KEYBOARD_TEXT) return DSN_ERR_TOO_BIG;
  text_ = prompt;
  out_ = reinterpret_cast<uint8_t*>(out);
  outCap_ = cap;
  return start(Op::TextInput);
}

int CrosspointServices::poll() {
  if (!done_) return dessen::kPending;
  pending_ = Op::None;
  return result_;
}

// Back or Home stops a transfer. Read between the client's reads, so a silent
// server is left after at most two read polls; once seen, the stop holds for this
// transfer.
bool CrosspointServices::cancelled() {
  if (stopped_) return true;
  input_.update();
  int x = 0;
  int y = 0;
  if (input_.wasHomeGesture()) {
    home_ = stopped_ = true;
  } else if (input_.wasReleased(MappedInputManager::Button::Back) ||
             (input_.wasScreenTapped(x, y) && isBackTap(x, y))) {
    backPending_ = stopped_ = true;
  }
  return stopped_;
}

// text_: "METHOD\0URL\0name\0value\0...\0", checked by the binding.
int CrosspointServices::runNet() {
  const char* method = text_.c_str();
  const char* url = method + strlen(method) + 1;
  const auto headers = headersAfter(url + strlen(url) + 1);
  const std::string body(reinterpret_cast<const char*>(body_), bodySize_);
  const size_t limit = std::min<size_t>(MAX_RESPONSE_BODY, outCap_ - 4);
  String response;
  const int status = pluginhttp::request(nullptr, url, method, body, headers, response, limit, nullptr,
                                         [this] { return cancelled(); });
  if (stopped_) return DSN_ERR_CANCELLED;
  if (status == pluginhttp::RESPONSE_TOO_BIG) return DSN_ERR_TOO_BIG;
  if (status < 0) return DSN_ERR_IO;
  out_[0] = (status >> 8) & 0xff;
  out_[1] = status & 0xff;
  out_[2] = out_[3] = 0;
  memcpy(out_ + 4, response.c_str(), response.length());
  return static_cast<int>(response.length());
}

int CrosspointServices::runFetch() {
  const char* url = text_.c_str() + strlen("GET") + 1;
  const auto headers = headersAfter(url + strlen(url) + 1);
  if (!pluginhttp::validRequest(url, "GET") || !pluginhttp::validHeaders(headers)) return DSN_ERR_INVALID;
  HttpDownloader::DownloadOptions options;
  options.headers = &headers;
  options.maxBytes = MAX_DOWNLOAD;
  options.stageAsPart = true;
  options.shouldCancel = [this] { return cancelled(); };
  const auto error = HttpDownloader::downloadToFile(url, dest_, nullptr, &stopped_, "", "", options);
  if (error == HttpDownloader::ABORTED) return DSN_ERR_CANCELLED;
  if (error == HttpDownloader::UNAUTHORIZED) return DSN_ERR_DENIED;
  if (error != HttpDownloader::OK) return DSN_ERR_IO;
  noteChangedFile(dest_);
  HalFile file = Storage.open(dest_.c_str());
  const int bytes = file ? static_cast<int>(file.fileSize()) : DSN_ERR_IO;
  file.close();
  return bytes;
}

int CrosspointServices::runKeygen() {
  RsaKeyPairDer pair;
  if (!crypto_->rsaGenerate(&pair)) return DSN_ERR_IO;
  if (pair.spki.size() > outCap_ || pair.pkcs8.size() > privCap_) return DSN_ERR_TOO_BIG;
  memcpy(out_, pair.spki.data(), pair.spki.size());
  memcpy(priv_, pair.pkcs8.data(), pair.pkcs8.size());
  return static_cast<int>(pair.spki.size()) << 16 | static_cast<int>(pair.pkcs8.size());
}

bool CrosspointServices::serviceAsyncWork() {
  if (done_) return true;
  stopped_ = false;
  switch (pending_) {
    case Op::Net:
      result_ = hasActiveStationWifiConnection() ? runNet() : DSN_ERR_IO;
      break;
    case Op::Fetch:
      result_ = hasActiveStationWifiConnection() ? runFetch() : DSN_ERR_IO;
      break;
    case Op::Keygen:
      result_ = runKeygen();
      break;
    case Op::WifiStart:
      if (!hasActiveStationWifiConnection()) {
        // What ActivityManager does before a Wi-Fi screen's onEnter().
#if CROSSDINK_GOODIES
        goodies_remote::waitForJoin();
#endif
        kosync_auto::yieldRadio();
        wifi_background_join::wait();
        if (WiFi.getMode() == WIFI_MODE_NULL) startedWifi_ = true;
        wifi_background_join::start();
      }
      pending_ = Op::WifiConnecting;
      return false;
    case Op::WifiConnecting:
      if (wifi_background_join::joining()) return false;
      result_ = hasActiveStationWifiConnection() ? 0 : DSN_ERR_IO;
      break;
    case Op::None:
    case Op::TextInput:
      return false;
  }
  done_ = true;
  return true;
}

void CrosspointServices::deliverText(const char* text) {
  const size_t n = strlen(text);
  if (n + 1 > outCap_) {
    result_ = DSN_ERR_TOO_BIG;
  } else {
    memcpy(out_, text, n + 1);
    result_ = static_cast<int>(n);
  }
  done_ = true;
}

void CrosspointServices::cancelText() {
  result_ = -1;  // text_input returns -1 on cancel
  done_ = true;
}

bool CrosspointServices::takeHome() { return std::exchange(home_, false); }

bool CrosspointServices::takeBack() { return std::exchange(backPending_, false); }

// ---- button hints and back button ----
// The theme draws its hints upright (Portrait) along the bottom, and none on a
// touch board, so that is the only case with a band to report.
int CrosspointServices::buttonHintsHeight() {
  if (gpio.hasTouch() || renderer_.getOrientation() != GfxRenderer::Orientation::Portrait) return 0;
  return UITheme::getInstance().getMetrics().buttonHintsHeight;
}

void CrosspointServices::drawButtonHints(freeink::ui::DrawTarget&, const freeink::ui::Rect&,
                                         const char* const labels[4]) {
  // The same remapping every firmware screen uses: the app names actions,
  // the user's settings say which key each is on.
  const auto keys = input_.mapLabels(labels[0], labels[1], labels[2], labels[3]);
  GUI.drawButtonHints(renderer_, keys.btn1, keys.btn2, keys.btn3, keys.btn4);
}

// The rect comes from the binding, cut to the safe area in the panel
// coordinates taps are read in; an empty one clears the target.
int CrosspointServices::backButton(const freeink::ui::Rect& rect) {
  back_[0] = rect.x;
  back_[1] = rect.y;
  back_[2] = rect.width;
  back_[3] = rect.height;
  return 0;
}

bool CrosspointServices::isBackTap(const int x, const int y) const {
  return x >= back_[0] && y >= back_[1] && x < back_[0] + back_[2] && y < back_[1] + back_[3];
}

#endif  // CROSSPOINT_DESSEN_APPS
