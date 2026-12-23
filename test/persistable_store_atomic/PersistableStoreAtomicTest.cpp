#include <HalStorage.h>
#include <PersistableStore.h>
#include <gtest/gtest.h>

namespace {
constexpr char STORE_PATH[] = "/.crossdink/recent.json";

JsonDocument documentWithPath(const char* path) {
  JsonDocument doc;
  doc["books"][0]["path"] = path;
  return doc;
}

const char* firstPath(const JsonDocument& doc) { return doc["books"][0]["path"] | ""; }
}  // namespace

class PersistableStoreAtomicTest : public testing::Test {
 protected:
  void SetUp() override { Storage.reset(); }
};

TEST_F(PersistableStoreAtomicTest, LoadsBackupWhenTornWriteLeftStoreUnparsable) {
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/new.epub")));
  Storage.put(STORE_PATH, R"({"books":[{"pa)");

  JsonDocument loaded;
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(firstPath(loaded), "/new.epub");
}

TEST_F(PersistableStoreAtomicTest, FailsWhenStoreAndBackupAreUnparsable) {
  Storage.put(STORE_PATH, "{");
  Storage.put(std::string(STORE_PATH) + ".bak", "{");

  JsonDocument loaded;
  EXPECT_FALSE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
}

TEST_F(PersistableStoreAtomicTest, RecoversBackupAfterInterruptedReplacement) {
  Storage.put(std::string(STORE_PATH) + ".bak", R"({"books":[{"path":"/old.epub"}]})");

  JsonDocument loaded;
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(firstPath(loaded), "/old.epub");
  EXPECT_TRUE(Storage.exists(STORE_PATH));
  EXPECT_FALSE(Storage.exists((std::string(STORE_PATH) + ".bak").c_str()));
}

TEST_F(PersistableStoreAtomicTest, RewritesBothCopiesInPlaceWithoutTemporaryFile) {
  Storage.put(STORE_PATH, R"({"books":[{"path":"/old.epub"}]})");
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/new.epub")));

  JsonDocument loaded;
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(firstPath(loaded), "/new.epub");
  EXPECT_EQ(Storage.readFile((std::string(STORE_PATH) + ".bak").c_str()), Storage.readFile(STORE_PATH));
  EXPECT_FALSE(Storage.exists((std::string(STORE_PATH) + ".tmp").c_str()));
}

TEST_F(PersistableStoreAtomicTest, ShorterSavePadsWithSpacesAndStillParses) {
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/a-long-book-name.epub")));
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/b.epub")));

  const String onCard = Storage.readFile(STORE_PATH);
  EXPECT_EQ(onCard.substr(onCard.size() - 5), "     ");
  JsonDocument loaded;
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(firstPath(loaded), "/b.epub");
  // The same document again is recognised through the padding and not rewritten.
  Storage.put(std::string(STORE_PATH) + ".bak", "sentinel");
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/b.epub")));
  EXPECT_EQ(Storage.readFile((std::string(STORE_PATH) + ".bak").c_str()), "sentinel");
}

namespace {
std::string learnedPath;
std::string learned;
bool learnedKnown = false;
void recordCard(const char* path, const char* data, const size_t len) {
  learnedPath = path;
  learnedKnown = data != nullptr;
  learned = data ? std::string(data, len) : std::string();
}
}  // namespace

TEST_F(PersistableStoreAtomicTest, ReportsWhatTheCardHoldsOnlyWhenTheFileItselfParses) {
  PersistableStoreBase::cardJson = &recordCard;
  JsonDocument loaded;

  Storage.put(STORE_PATH, R"({"books":[{"path":"/a.epub"}]}  )");
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_EQ(learnedPath, STORE_PATH);
  EXPECT_TRUE(learnedKnown);
  EXPECT_EQ(learned, R"({"books":[{"path":"/a.epub"}]})");

  // Loaded from the .bak copy: the file itself is torn, so nothing is known.
  Storage.put(std::string(STORE_PATH) + ".bak", R"({"books":[{"path":"/b.epub"}]})");
  Storage.put(STORE_PATH, "{");
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_FALSE(learnedKnown);

  PersistableStoreBase::cardJson = nullptr;
}

TEST_F(PersistableStoreAtomicTest, WritesWithoutReadingBackWhenToldTheCardDiffers) {
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, documentWithPath("/b.epub")));
  Storage.put(std::string(STORE_PATH) + ".bak", "sentinel");
  String json;
  PersistableStoreBase::serializeDoc(documentWithPath("/b.epub"), json);
  ASSERT_TRUE(PersistableStoreBase::writeStringToFileAtomically(STORE_PATH, json, false));
  EXPECT_EQ(Storage.readFile((std::string(STORE_PATH) + ".bak").c_str()), Storage.readFile(STORE_PATH));
}

// The two saves have equal lengths, so any cut between them leaves JSON that parses.
TEST_F(PersistableStoreAtomicTest, MixOfTwoSavesLoadsTheBackup) {
  const auto twoBooks = [](const char* first, const char* second) {
    JsonDocument doc;
    doc["books"][0]["path"] = first;
    doc["books"][1]["path"] = second;
    return doc;
  };
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, twoBooks("/a.epub", "/b.epub")));
  const String before = Storage.readFile(STORE_PATH);
  ASSERT_TRUE(PersistableStoreBase::writeDocToFileAtomically(STORE_PATH, twoBooks("/c.epub", "/d.epub")));
  const String after = Storage.readFile(STORE_PATH);
  ASSERT_EQ(before.size(), after.size());

  const size_t cut = after.find("/d.epub");
  Storage.put(STORE_PATH, after.substr(0, cut) + before.substr(cut));  // c + b, with the old checksum
  JsonDocument loaded;
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(loaded["books"][1]["path"] | "", "/d.epub");

  // Edited on a computer: the checksum no longer fits, but it is the backup's, so the edit counts.
  std::string edited = after;
  edited.replace(edited.find("/d.epub"), 7, "/edit.epub");
  Storage.put(STORE_PATH, edited);
  loaded.clear();
  ASSERT_TRUE(PersistableStoreBase::readDocFromFile(STORE_PATH, loaded));
  EXPECT_STREQ(loaded["books"][1]["path"] | "", "/edit.epub");
}
