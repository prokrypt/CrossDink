#pragma once
#include <ContentProtection.h>
#include <Memory.h>
#include <MonoDither.h>
#include <Print.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Epub/BookMetadataCache.h"
#include "Epub/EpubBodyTextSize.h"
#include "Epub/css/CssParser.h"
#include "Epub/image/PxcV2.h"

class ZipFile;
class ZipFileStreamReader;
class GfxRenderer;
class HtmlInflateStream;

class Epub {
 public:
  struct SyncMetadata {
    std::string isbn, asin, series, seriesIndex;
  };
  bool loadSyncMetadata(SyncMetadata& metadata);

 private:
  mutable std::unique_ptr<freeink::content::ContentDecryptor> decryptor;
  bool openProtection() const;
  mutable std::string protectionError;
  // the ncx file (EPUB 2)
  std::string tocNcxItem;
  // the nav file (EPUB 3)
  std::string tocNavItem;
  // the guide TOC page (EPUB 2)
  std::string tocGuideItem;
  // where is the EPUBfile?
  std::string filepath;
  // the base path for items in the EPUB file
  std::string contentBasePath;
  // Stable cache path based on filepath
  std::string cachePath;
  // Spine and TOC cache
  std::unique_ptr<BookMetadataCache> bookMetadataCache;
  // CSS parser for styling
  std::unique_ptr<CssParser> cssParser;
  bool cssCacheReady = false;
  // CSS files
  std::vector<std::string> cssFiles;
  struct LocationSpineEntry {
    uint32_t startLocation = 0;
    uint32_t endLocation = 0;
    uint32_t wordStart = 0;
    uint32_t wordCount = 0;
    uint16_t chapterGroup = UINT16_MAX;
  };
  struct LocationChapterGroupEntry {
    uint16_t firstSpineIndex = 0;
    uint16_t lastSpineIndex = 0;
    bool valid = false;
  };

 public:
  bool ensureOptimizerImageIndex();
  // False once the index is ready or the book has none: no scratch needed.
  bool optimizerImageIndexPending() const { return !optimizerIndexReady && !optimizerManifestAbsent; }
  enum class OpenFailure : uint8_t {
    None,
    OutOfMemory,
    InvalidOrUnreadable,
    ProtectedUnavailable,
    LoanExpired,
    LoanClockUnavailable,
  };

  struct SourceChildRange {
    char name[12] = {};
    uint16_t offset = 0;
    uint16_t count = 0;
  };
  struct SourceSpineMapEntry {
    uint16_t sourceSpineIndex = UINT16_MAX;
    uint16_t firstRange = 0;
    uint8_t rangeCount = 0;
    uint8_t containerDepth = 0;
  };

 private:
  std::unique_ptr<LocationSpineEntry[]> locationSpine;
  size_t locationSpineCount = 0;
  mutable OptimizerFormat::Record optimizerLastHit;
  // The next-chapter worker and the render task both look images up.
  mutable portMUX_TYPE optimizerHitMux = portMUX_INITIALIZER_UNLOCKED;
  mutable std::unique_ptr<PxcV2Workspace> optimizerWorkspace;
  uint16_t optimizerIndexCount = 0;
  bool optimizerIndexReady = false;
  bool optimizerManifestAbsent = false;  // scanned (or remembered): no optimizer manifest
  bool optionalManifestsAbsent();
  bool findOptimizerImage(const std::string& itemHref, OptimizerFormat::Record& out) const;
  std::unique_ptr<LocationChapterGroupEntry[]> locationChapterGroups;
  size_t locationChapterGroupCount = 0;
  std::unique_ptr<SourceSpineMapEntry[]> sourceSpineMap;
  std::unique_ptr<SourceChildRange[]> sourceChildRanges;
  size_t sourceSpineMapCount = 0;
  size_t sourceChildRangeCount = 0;
  uint16_t sourceSpineCount = 0;
  uint32_t totalLocations = 0;
  uint32_t totalWords = 0;
  uint32_t wordsPerReferencePage = 0;
  uint32_t totalReferencePages = 0;
  bool referencePagesUseCharacters = false;
  bool xLocationsLoaded = false;
  OpenFailure lastLoadFailure = OpenFailure::None;
  bool sourceSpineMapDeclared = false;
  std::atomic<bool> bodyTextMeasured_{false};
  std::array<uint16_t, EpubBodyTextSize::LOOKUPS> bodyTextScales_{256, 256};
  void measureBodyTextScales();
  bool sampleBodyText(int spineIndex, size_t sampleBytes, EpubBodyTextSize& size, bool& reachedEnd) const;
  bool optimizerChoseBodyTextSize();
  enum class CssParseStatus : uint8_t {
    Failed,
    Partial,
    RuleLimited,
    Complete,
  };

  bool findContentOpfFile(std::string* contentOpfFile, ZipFile* sharedZip = nullptr) const;
  bool parseContentOpf(BookMetadataCache::BookMetadata& bookMetadata, bool writeSpineEntries = true,
                       bool collectCssFiles = true, bool metadataOnly = false, std::string* seriesIndex = nullptr,
                       SyncMetadata* syncMetadata = nullptr, ZipFile* sharedZip = nullptr);
  bool parseTocNcxFile(ZipFile* sharedZip = nullptr) const;
  bool parseTocNavFile(ZipFile* sharedZip = nullptr) const;
  CssParseStatus parseCssFiles(bool forceRebuild = false, bool preserveExistingPartialOnFailure = false) const;
  void discoverCssFilesFromZip(ZipFile* sharedZip = nullptr);
  void releaseCssFileList();
  std::unique_ptr<CssParser> loadLinkedCss(std::vector<std::string> sheets) const;
  bool parseChapterSheet(CssParser& parser, const std::string& cssPath, const std::string& tmpPath) const;
  void recordBookPath() const;

 public:
  enum class XLocationLoadMode : uint8_t {
    Immediate,
    Skip,
  };

  explicit Epub(std::string filepath, const std::string& cacheDir);
  ~Epub() = default;
  // Folder named by the book's content key (see Epub.cpp), so it survives a
  // move or rename. Reads the file's last 16 KB the first time per path.
  static std::string cachePathForFilePath(const std::string& filepath, const std::string& cacheDir);
  // The content key itself; false when the file cannot be read.
  static bool contentKeyFor(const std::string& filepath, uint64_t& out);
  // Content keys read from the card (memo misses) since boot; scan counters only.
  static uint32_t contentKeyReads();
  // Drops remembered content keys; call after a book file is replaced.
  static void forgetCacheKeys();
  // Resolve the cache path and copy an older path-keyed /.crosspoint cache in
  // if needed, without loading the EPUB's metadata/location indexes.
  static std::string resolveCachePathForFilePath(const std::string& filepath, const std::string& cacheDir);
  // Where the book's saved data is now, for a look without writing: its cache
  // folder, else the older path-keyed /.crosspoint one when that exists.
  static std::string existingCachePathForFilePath(const std::string& filepath, const std::string& cacheDir);

  // True when a metadata cache already exists for this book, i.e. load() will
  // hit the fast path instead of rebuilding. Cheap: no parsing, just a stat.
  static bool hasCache(const std::string& filepath, const std::string& cacheDir);
  std::string& getBasePath() { return contentBasePath; }
  bool load(bool buildIfMissing = true, bool skipLoadingCss = false,
            XLocationLoadMode xLocationLoadMode = XLocationLoadMode::Immediate, bool cacheCumulativeSpineSizes = false);
  // Title and author only, without building the spine/TOC/CSS/cover caches
  // load() does. Reuses an existing metadata cache when there is one unless
  // allowCachedMetadata is false. Cache invalidation is the caller's job, so
  // metadata reads cannot delete per-book progress or settings. Parsing stops
  // at </metadata>, before the manifest. Used by the
  // Library index builder, which reads every EPUB on the card and cannot
  // afford a full load() per book.
  bool loadMetadata(std::string& title, std::string& author, bool allowCachedMetadata = true,
                    std::string* series = nullptr, std::string* genre = nullptr, std::string* seriesIndex = nullptr);
  // Loads optional stable-page and source-spine metadata after a Skip-mode open.
  // Failure leaves normal size-based progress available.
  bool loadXLocations();
  OpenFailure getLastLoadFailure() const { return lastLoadFailure; }
  bool clearCache() const;
  void setupCacheDir() const;
  const std::string& getCachePath() const;
  const std::string& getPath() const;
  const std::string& getTitle() const;
  const std::string& getAuthor() const;
  const std::string& getLanguage() const;
  // True when parsed EPUB metadata identifies a cover image. Requires load().
  bool hasCoverImage() const;
  std::string getCoverBmpPath(bool cropped = false, bool imageLevels = false) const;
  bool generateCoverBmp(bool cropped = false, const GfxRenderer* renderer = nullptr, int readerFontId = 0,
                        bool imageLevels = false) const;
  std::string getThumbBmpPath() const;
  // Deprecated compatibility wrapper; forwards to getThumbBmpPath(0, height).
  [[deprecated("use getThumbBmpPath(int width, int height)")]]
  std::string getThumbBmpPath(int height) const;
  // Returns the thumbnail cache path. width <= 0 derives the default 3:5
  // (width:height) thumbnail width from height; height <= 0 uses the default
  // thumbnail height.
  std::string getThumbBmpPath(int width, int height) const;
  // Returns a Minimal-style adaptive thumbnail path. Normal cover ratios fill
  // the requested box; unusual ratios are contained inside the box.
  std::string getAdaptiveThumbBmpPath(int width, int height) const;
  // Deprecated compatibility wrapper; forwards to generateThumbBmp(0, height).
  [[deprecated("use generateThumbBmp(int width, int height)")]]
  bool generateThumbBmp(int height, const GfxRenderer* renderer = nullptr, int readerFontId = 0) const;
  // Writes a thumbnail BMP to cache. width <= 0 derives the default 3:5
  // (width:height) thumbnail width from height; height <= 0 uses the default
  // thumbnail height.
  // Returns false on missing cache/cover, unsupported image format, or conversion failure.
  bool generateThumbBmp(int width, int height, const GfxRenderer* renderer = nullptr, int readerFontId = 0) const;
  // Generate a Home thumbnail from the EPUB cover without building reader pages or indexes.
  // The cover grid's own thumb (coverGridThumbnailPath). Parses the OPF unless the metadata cache is loaded.
  bool generateCoverGridThumbnail(int width, int height);
  // Writes a thumbnail that can either crop-to-fill or contain unusual cover
  // ratios, depending on the source image dimensions.
  bool generateAdaptiveThumbBmp(int width, int height, const GfxRenderer* renderer = nullptr,
                                int readerFontId = 0) const;
  uint8_t* readItemContentsToBytes(const std::string& itemHref, size_t* size = nullptr,
                                   bool trailingNullByte = false) const;
  // Fails soon after *cancel turns true, also inside an encrypted item.
  bool readItemContentsToStream(const std::string& itemHref, Print& out, size_t chunkSize, bool allowEarlyStop = false,
                                const std::atomic<bool>* cancel = nullptr) const;
  // Publisher-font access also reverses declared Adobe font obfuscation.
  bool readFontContentsToStream(const std::string& itemHref, Print& out, size_t chunkSize) const;
  // Stops early and fails, removing destPath, once *cancel turns true.
  bool extractItemToFile(const std::string& itemHref, const std::string& destPath, size_t chunkSize = 4096,
                         const std::atomic<bool>* cancel = nullptr) const;
  // Inflates an item into a new PSRAM buffer, so a book image can be decoded
  // without an SD copy. Empty (size 0) when PSRAM is short, or the read fails
  // or is cancelled; the caller then extracts to the card.
  HeapByteBuffer readItemToPsram(const std::string& itemHref, size_t& size,
                                 const std::atomic<bool>* cancel = nullptr) const;
  bool getItemSize(const std::string& itemHref, size_t* size) const;
  struct ItemIdentity {
    uint32_t crc32 = 0;
    uint32_t compressedSize = 0;
    uint32_t uncompressedSize = 0;
    bool encrypted = false;
    bool adobeObfuscated = false;
    std::array<uint8_t, 16> adobeKey{};
  };
  // ZIP identity lets callers reuse extracted, unencrypted resources across
  // reader sessions. Protected resources must include their decryption key in
  // cache identity, so callers should treat them as session-only.
  bool getItemIdentity(const std::string& itemHref, ItemIdentity& identity) const;
  bool getOptimizerImageDimensions(const std::string& itemHref, uint16_t& width, uint16_t& height) const;
  // Seeds the normal local cache from an exact optimizer sidecar, or streams a
  // bounded nearest-neighbour resize into that cache when the device differs.
  bool seedOptimizerImageCache(const std::string& itemHref, int expectedWidth, int expectedHeight,
                               const std::string& destPxcPath) const;
  BookMetadataCache::SpineEntry getSpineItem(int spineIndex) const;
  BookMetadataCache::TocEntry getTocItem(int tocIndex) const;
  int getSpineItemsCount() const;
  int getTocItemsCount() const;
  int getSpineIndexForTocIndex(int tocIndex) const;
  int getTocIndexForSpineIndex(int spineIndex) const;
  bool isNavigationDocumentSpine(int spineIndex, bool* scanSucceeded = nullptr) const;
  size_t getCumulativeSpineItemSize(int spineIndex) const;
  int getSpineIndexForTextReference() const;

  size_t getBookSize() const;
  bool hasStablePageNumbers() const;
  bool resolveReferenceTextProgress(int spineIndex, uint32_t textOffset, uint32_t sectionTextLength,
                                    double& completedUnits, double& totalUnits) const;
  uint32_t getReferencePageCount() const { return hasStablePageNumbers() ? totalReferencePages : 0; }
  float calculateSizeProgress(int currentSpineIndex, float currentSpineRead) const;
  float calculateProgress(int currentSpineIndex, float currentSpineRead) const;
  // percent is 0.0-100.0; callers may pass fractional values from decimal keypad entry.
  bool resolveLocationPercentToSpineProgress(float percent, int& spineIndex, float& spineProgress) const;
  bool resolveReferencePage(int currentSpineIndex, float currentSpineRead, uint32_t& currentPage,
                            uint32_t& pageCount) const;
  bool resolveReferencePageToSpineProgress(uint32_t page, int& spineIndex, float& spineProgress) const;
  bool resolveReferencePageTarget(uint32_t page, int& spineIndex, float& spineProgress, uint32_t& spineUnitOffset,
                                  uint32_t& spineUnitCount, bool& usesCharacters) const;
  bool resolveChapterGroupRange(int currentSpineIndex, int& firstSpineIndex, int& lastSpineIndex) const;
  bool hasChapterGroups() const { return locationChapterGroupCount > 0; }
  bool hasSourceSpineMap() const { return sourceSpineMapCount > 0; }
  bool requiresSourceSpineMap() const { return (hasChapterGroups() || sourceSpineMapDeclared) && !hasSourceSpineMap(); }
  bool getSourceSpineMapEntry(int currentSpineIndex, SourceSpineMapEntry& entry) const;
  const SourceChildRange* getSourceChildRange(const SourceSpineMapEntry& entry, size_t ordinal) const;
  bool findCurrentSpineForSource(int sourceIndex, uint8_t containerDepth, const char* childName,
                                 uint16_t sourceSiblingIndex, int& currentSpineIndex,
                                 uint16_t& currentSiblingIndex) const;
  // Book-wide rules, for the fonts and sizes the book uses. Chapter layout must use loadChapterCss().
  CssParser* getCssParser() const { return cssParser.get(); }
  // Rules of only the stylesheets this chapter links, in link order, compiled on first use.
  // Reads the links from stream (then rewinds it) when given, else from htmlPath. Null when the
  // chapter or its rules cannot be read or stored.
  std::unique_ptr<CssParser> loadChapterCss(const std::string& htmlPath, const std::string& chapterHref,
                                            HtmlInflateStream* stream = nullptr) const;
  // The same for the start of a chapter held in memory.
  std::unique_ptr<CssParser> loadSampleCss(std::string_view html, const std::string& chapterHref) const;
  // Size most of the book's prose is styled at (see EpubBodyTextSize), 256 when there is nothing to
  // correct. The first call reads the answer from the book's cache, or measures the book once ever.
  uint16_t bodyTextScale(EpubRenderMode mode);
  // Load or build the CSS rule cache on demand when the reader enables
  // publisher styles after opening a book with CSS loading skipped.
  bool ensureCssCache();
  int resolveHrefToSpineIndex(const std::string& href, int sourceSpineIndex) const;

 private:
  std::string getCachedCoverImagePath(const std::string& coverImageHref) const;
  bool ensureCachedCoverImage(const std::string& coverImageHref, std::string& outPath) const;
  bool generateThumbBmpInternal(int width, int height, bool adaptiveContain, const GfxRenderer* renderer,
                                int readerFontId, const std::string* coverHrefOverride = nullptr,
                                MonoDither monoDither = MonoDither::Atkinson) const;
};
