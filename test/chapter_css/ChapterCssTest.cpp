#include <ChapterCss.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <HtmlInflateStream.h>
#include <ZipFile.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {
// Stylesheets of the fake book: path, text.
std::vector<std::pair<std::string, std::string>> sheets;
size_t extractions = 0;
std::string failingSheet;

uint32_t fakeCrc(const std::string& text) {
  return static_cast<uint32_t>(ZipFile::fnvHash64(text.data(), text.size()));
}

void put(std::vector<uint8_t>& out, const uint32_t value, const int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

// Only a central directory: the stub below serves the stylesheet text.
void writeBook() {
  std::vector<uint8_t> out;
  for (const auto& [name, text] : sheets) {
    put(out, 0x02014b50, 4);
    out.resize(out.size() + 12);
    put(out, fakeCrc(text), 4);
    put(out, 0, 4);
    put(out, static_cast<uint32_t>(text.size()), 4);
    put(out, static_cast<uint32_t>(name.size()), 2);
    out.resize(out.size() + 16);
    out.insert(out.end(), name.begin(), name.end());
  }
  const auto directoryBytes = static_cast<uint32_t>(out.size());
  put(out, 0x06054b50, 4);
  put(out, 0, 4);
  put(out, static_cast<uint32_t>(sheets.size()), 2);
  put(out, static_cast<uint32_t>(sheets.size()), 2);
  put(out, directoryBytes, 4);
  put(out, 0, 4);
  put(out, 0, 2);
  Storage.put("/book.epub", std::move(out));
}

std::vector<uint8_t> chapter(const std::string& head) {
  const std::string html = "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head>" + head +
                           "</head><body><link rel=\"stylesheet\" href=\"../late.css\"/><p>x</p></body></html>";
  return {html.begin(), html.end()};
}

std::string sheetLink(const std::string& href, const std::string& rel = "stylesheet") {
  return "<link rel=\"" + rel + "\" type=\"text/css\" href=\"" + href + "\"/>";
}

class ChapterCss : public testing::Test {
 protected:
  void SetUp() override {
    Storage.reset();
    extractions = 0;
    failingSheet.clear();
    sheets = {{"OPS/css/a.css", "p { font-weight: bold; text-align: left }"},
              {"OPS/css/b c.css", "p { font-weight: normal; font-style: italic }"},
              {"OPS/css/unlinked.css", "p { text-align: right }"}};
  }

  std::unique_ptr<CssParser> load(const std::string& head) {
    writeBook();
    Storage.put("/ch.html", chapter(head));
    return Epub("/book.epub", "/cache").loadChapterCss("/ch.html", "OPS/text/ch.xhtml");
  }
};
}  // namespace

Epub::Epub(std::string path, const std::string& cacheDir) : filepath(std::move(path)), cachePath(cacheDir) {}
BookMetadataCache::~BookMetadataCache() = default;
HtmlInflateStream::~HtmlInflateStream() = default;
// The real ones need a card with folders; test/fs_helpers covers them.
std::string FsHelpers::normalisePath(const std::string& path) {
  return std::filesystem::path("/" + path).lexically_normal().string().substr(1);
}
std::string FsHelpers::decodeUriEscapes(const std::string& path) {
  std::string out = path;
  for (size_t at; (at = out.find("%20")) != std::string::npos;) out.replace(at, 3, " ");
  return out;
}
size_t HtmlInflateStream::read(void*, size_t) { return 0; }
bool Epub::readItemContentsToStream(const std::string& href, Print& out, size_t, bool, const std::atomic<bool>*) const {
  ++extractions;
  for (const auto& [name, text] : sheets) {
    if (name == href && name != failingSheet)
      return out.write(reinterpret_cast<const uint8_t*>(text.data()), text.size()) == text.size();
  }
  return false;
}

TEST_F(ChapterCss, UsesOnlyLinkedSheetsInLinkOrder) {
  const auto only = load(sheetLink("../css/a.css"));
  ASSERT_TRUE(only);
  auto style = only->resolveStyle("p", "");
  EXPECT_EQ(style.fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(style.hasFontStyle());
  EXPECT_EQ(style.textAlign, CssTextAlign::Left);

  const auto both = load(sheetLink("../css/a.css") + sheetLink("./../css/./b%20c.css#x"));
  ASSERT_TRUE(both);
  EXPECT_EQ(both->resolveStyle("p", "").fontWeight, CssFontWeight::Normal);

  const auto reversed = load(sheetLink("../css/b%20c.css") + sheetLink("../css/a.css"));
  ASSERT_TRUE(reversed);
  style = reversed->resolveStyle("p", "");
  EXPECT_EQ(style.fontWeight, CssFontWeight::Bold);
  EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
}

TEST_F(ChapterCss, IgnoresAlternateExternalMissingAndBodyLinks) {
  sheets.push_back({"OPS/late.css", "p { font-weight: bold }"});
  const auto css =
      load(sheetLink("../css/a.css", "alternate stylesheet") + sheetLink("https://example.com/a.css") +
           sheetLink("//example.com/a.css") + sheetLink("../css/gone.css") + sheetLink("../css/a.css", "icon"));
  ASSERT_TRUE(css);
  EXPECT_TRUE(css->empty());
  EXPECT_EQ(extractions, 0u);
}

TEST_F(ChapterCss, CompilesOnceForChaptersWithTheSameContent) {
  sheets.push_back({"OPS/css/copy.css", sheets[0].second});
  ASSERT_TRUE(load(sheetLink("../css/a.css")));
  EXPECT_EQ(extractions, 1u);
  const auto copy = load(sheetLink("../css/copy.css"));
  ASSERT_TRUE(copy);
  EXPECT_EQ(extractions, 1u);
  EXPECT_EQ(copy->resolveStyle("p", "").fontWeight, CssFontWeight::Bold);
}

TEST_F(ChapterCss, SharesTheBookCacheWhenItWasBuiltFromTheSameSheets) {
  // Marks the book cache with a rule no sheet has, to tell which cache was read.
  Storage.put("book.css",
              {'p', '{', 'f', 'o', 'n', 't', '-', 's', 't', 'y', 'l', 'e', ':', 'i', 't', 'a', 'l', 'i', 'c', '}'});
  HalFile file;
  ASSERT_TRUE(Storage.openFileForRead("test", "book.css", file));
  CssParser book("/cache");
  ASSERT_TRUE(book.loadFromStream(file));
  ASSERT_TRUE(book.saveToCache());
  ChapterCssKey key;
  key.add(fakeCrc(sheets[0].second), static_cast<uint32_t>(sheets[0].second.size()));
  Storage.put(key.bookMarker("/cache"), {});

  const auto shared = load(sheetLink("../css/a.css"));
  ASSERT_TRUE(shared);
  EXPECT_EQ(extractions, 0u);
  EXPECT_EQ(shared->resolveStyle("p", "").fontStyle, CssFontStyle::Italic);

  // An incomplete book cache is not enough for a chapter.
  ASSERT_TRUE(book.saveToCache(false));
  const auto own = load(sheetLink("../css/a.css"));
  ASSERT_TRUE(own);
  EXPECT_EQ(own->resolveStyle("p", "").fontWeight, CssFontWeight::Bold);
}

TEST_F(ChapterCss, ImportedRulesRankBelowTheImportingSheet) {
  sheets.push_back({"OPS/css/main.css",
                    "@charset \"utf-8\"; @import url(\"sub/base.css\") screen; @import 'main.css';"
                    " p { font-weight: normal }"});
  sheets.push_back({"OPS/css/sub/base.css", "@import '../b c.css'; p { font-weight: bold; text-align: right }"});
  const auto css = load(sheetLink("../css/main.css"));
  ASSERT_TRUE(css);
  const auto style = css->resolveStyle("p", "");
  EXPECT_EQ(style.fontWeight, CssFontWeight::Normal);
  EXPECT_EQ(style.textAlign, CssTextAlign::Right);
  EXPECT_EQ(style.fontStyle, CssFontStyle::Italic);
}

TEST_F(ChapterCss, KeepsReadableSheetsAndRetriesTheFailedOneLater) {
  failingSheet = "OPS/css/b c.css";
  const std::string head = sheetLink("../css/a.css") + sheetLink("../css/b%20c.css");
  const auto partial = load(head);
  ASSERT_TRUE(partial);
  EXPECT_EQ(partial->resolveStyle("p", "").fontWeight, CssFontWeight::Bold);
  failingSheet.clear();
  const auto full = load(head);
  ASSERT_TRUE(full);
  EXPECT_EQ(full->resolveStyle("p", "").fontStyle, CssFontStyle::Italic);
}

TEST_F(ChapterCss, ReadsLinksFromASampleCutOffMidChapter) {
  writeBook();
  const auto bytes = chapter(sheetLink("../css/a.css"));
  const std::string html(bytes.begin(), bytes.end());
  const auto css =
      Epub("/book.epub", "/cache").loadSampleCss(html.substr(0, html.find("</body>")), "OPS/text/ch.xhtml");
  ASSERT_TRUE(css);
  EXPECT_EQ(css->resolveStyle("p", "").fontWeight, CssFontWeight::Bold);
}

TEST_F(ChapterCss, KeepsLinksBeforeMalformedMarkup) {
  const auto css = load(sheetLink("../css/a.css") + "<broken");
  ASSERT_TRUE(css);
  EXPECT_EQ(css->resolveStyle("p", "").fontWeight, CssFontWeight::Bold);
  EXPECT_FALSE(Epub("/book.epub", "/cache").loadChapterCss("/missing.html", "OPS/text/ch.xhtml"));
}
