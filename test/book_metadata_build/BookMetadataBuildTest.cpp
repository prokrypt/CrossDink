#include <BookMetadataCache.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace {

void put(std::vector<uint8_t>& out, const uint32_t value, const int bytes) {
  for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

// A zip of (name, uncompressed size) central-directory entries; indexing never reads the members.
std::vector<uint8_t> directoryOnlyZip(const std::vector<std::pair<std::string, uint32_t>>& entries) {
  std::vector<uint8_t> out;
  for (const auto& [name, size] : entries) {
    put(out, 0x02014b50, 4);
    out.resize(out.size() + 20);
    put(out, size, 4);
    put(out, static_cast<uint32_t>(name.size()), 2);
    out.resize(out.size() + 16);
    out.insert(out.end(), name.begin(), name.end());
  }
  const auto directoryBytes = static_cast<uint32_t>(out.size());
  put(out, 0x06054b50, 4);
  put(out, 0, 4);
  put(out, static_cast<uint32_t>(entries.size()), 2);
  put(out, static_cast<uint32_t>(entries.size()), 2);
  put(out, directoryBytes, 4);
  put(out, 0, 4);
  put(out, 0, 2);
  return out;
}

class BookMetadataBuild : public testing::TestWithParam<int> {
 protected:
  void SetUp() override { Storage.reset(); }
};

// Small and large books take the same path: chapters found by path, sizes from the zip directory.
TEST_P(BookMetadataBuild, MapsContentsAndSizesChapters) {
  const int chapters = GetParam();
  const auto href = [](const int i) { return "OEBPS/chapter-" + std::to_string(i) + ".xhtml"; };
  std::vector<std::pair<std::string, uint32_t>> entries;
  for (int i = chapters; i-- > 0;) entries.emplace_back(href(i), 100 + i);
  Storage.put("/book.epub", directoryOnlyZip(entries));

  BookMetadataCache cache("/cache");
  ASSERT_TRUE(cache.beginWrite());
  ASSERT_TRUE(cache.beginContentOpfPass());
  for (int i = 0; i < chapters; ++i) cache.createSpineEntry(href(i));
  cache.createSpineEntry(href(0));       // listed twice
  cache.createSpineEntry("gone.xhtml");  // not in the zip
  ASSERT_TRUE(cache.endContentOpfPass());
  ASSERT_TRUE(cache.beginTocPass());
  cache.createTocEntry("First", href(0), "", 1);
  cache.createTocEntry("Section", href(0), "part", 2);
  cache.createTocEntry("Last", href(chapters - 1), "", 1);
  cache.createTocEntry("Missing", "nowhere.xhtml", "", 1);
  ASSERT_TRUE(cache.endTocPass());
  ASSERT_TRUE(cache.endWrite());
  ASSERT_TRUE(cache.buildBookBin("/book.epub", {}));

  BookMetadataCache reader("/cache");
  ASSERT_TRUE(reader.load());
  ASSERT_EQ(reader.getSpineCount(), chapters + 2);
  ASSERT_EQ(reader.getTocCount(), 4);
  EXPECT_EQ(reader.getTocEntry(0).spineIndex, 0);
  EXPECT_EQ(reader.getTocEntry(1).anchor, "part");
  EXPECT_EQ(reader.getTocEntry(1).spineIndex, 0);
  EXPECT_EQ(reader.getTocEntry(2).title, "Last");
  EXPECT_EQ(reader.getTocEntry(2).spineIndex, chapters - 1);
  EXPECT_EQ(reader.getTocEntry(3).spineIndex, -1);

  size_t total = 0;
  for (int i = 0; i < chapters; ++i) {
    total += 100 + i;
    const auto spine = reader.getSpineEntry(i);
    EXPECT_EQ(spine.href, href(i));
    EXPECT_EQ(spine.cumulativeSize, total);
    EXPECT_EQ(spine.tocIndex, i == chapters - 1 ? 2 : 0);
  }
  EXPECT_EQ(reader.getSpineEntry(chapters).cumulativeSize, total + 100);
  EXPECT_EQ(reader.getSpineEntry(chapters + 1).cumulativeSize, total + 100);
}

INSTANTIATE_TEST_SUITE_P(Sizes, BookMetadataBuild, testing::Values(2, 40, 700));

}  // namespace
