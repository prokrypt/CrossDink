#include <gtest/gtest.h>

#include <functional>
#include <vector>

#include "EpubReaderUtils.h"

// Resume from newer CrossPoint firmware's cache folder (EpubReaderUtils::loadProgressForReader).
class CrossPointProgressTest : public testing::Test {
 protected:
  Epub epub;
  EpubReaderUtils::Progress loaded;
  bool unreadable = false;
  const std::string nativePath = epub.getCachePath() + "/progress.bin";

  void SetUp() override {
    Storage.reset();
    put(epub.getPath(), std::vector<uint8_t>(37));
    Storage.setModified(epub.getPath(), 100);
  }

  static void put(const std::string& path, const std::vector<uint8_t>& bytes) {
    HalFile file;
    ASSERT_TRUE(Storage.openFileForWrite("TEST", path, file));
    file.write(bytes.data(), bytes.size());
  }

  std::string source(const int size = 37, const int modified = 100) const {
    return "/.crosspoint/epub_" + std::to_string(std::hash<std::string>{}(epub.getPath())) + "_" +
           std::to_string(size) + "_" + std::to_string(modified) + "/progress.bin";
  }

  bool load() { return EpubReaderUtils::loadProgressForReader(epub, loaded, unreadable); }
};

TEST_F(CrossPointProgressTest, ResumesTheExactFileThenPrefersItsOwnSave) {
  put(source(), {1, 0, 2, 0, 10, 0, 75, 0, 0, 0});
  EXPECT_FALSE(EpubReaderUtils::loadProgress(epub, loaded));  // only the reader entry looks there
  ASSERT_TRUE(load());
  EXPECT_EQ(loaded.spineIndex, 1);
  EXPECT_EQ(loaded.pageNumber, 2);
  EXPECT_EQ(loaded.pageCount, 10);
  EXPECT_EQ(loaded.visibleTextOffset, 75u);
  EXPECT_FALSE(Storage.exists(nativePath.c_str()));

  ASSERT_TRUE(EpubReaderUtils::saveProgress(epub, 1, 3, 16, 85));
  ASSERT_TRUE(load());
  EXPECT_EQ(loaded.pageNumber, 3);
}

TEST_F(CrossPointProgressTest, IgnoresAnotherVersionOfTheFile) {
  put(source(38), {1, 0, 2, 0});
  put(source(37, 101), {1, 0, 2, 0});
  EXPECT_FALSE(load());
  Storage.setModified(epub.getPath(), 0);
  put(source(37, 0), {1, 0, 2, 0});
  EXPECT_FALSE(load());
}

TEST_F(CrossPointProgressTest, KeepsADamagedOwnSlot) {
  put(source(), {1, 0, 2, 0});
  put(nativePath + ".bak", {255});
  EXPECT_FALSE(load());
  EXPECT_TRUE(unreadable);
  Storage.remove((nativePath + ".bak").c_str());
  EXPECT_TRUE(load());
  EXPECT_FALSE(unreadable);
}

TEST_F(CrossPointProgressTest, RejectsBadPositions) {
  put(source(), {11, 0, 2, 0, 10, 0});  // past the end-of-book spine index
  EXPECT_FALSE(load());
  put(source(), {1, 0, 2, 0, 10});  // no such record size
  EXPECT_FALSE(load());
  put(source(), {10, 0, 0, 0, 0, 0});
  EXPECT_TRUE(load());
}
