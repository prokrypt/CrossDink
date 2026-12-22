#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <SecureHttpClient.h>
#include <gtest/gtest.h>

#include "StatsUploadClient.h"

namespace {
using Result = StatsUploadClient::Result;
constexpr const char* PATH = "/download.tmp";
constexpr size_t LIMIT = 26624;
class ClippingDownloadTransport : public ::testing::Test {
 protected:
  void SetUp() override {
    testHttp = {};
    testCredentials = {};
    ESP = {};
    Storage.files.clear();
    failBookmarkWriteOpen = failBookmarkSync = failBookmarkClose = false;
    maxBookmarkWriteBytes = -1;
  }
  void TearDown() override {
    EXPECT_FALSE(testHttp.connected);
    EXPECT_FALSE(bookmarkMockWriting);
  }
};
}  // namespace

TEST_F(ClippingDownloadTransport, StreamsMaximumResponseWithC3MemoryHeadroom) {
  // Enough for TLS, but not for TLS plus the former 26 KiB response buffer.
  testHttp.body.assign(LIMIT, 'x');
  StatsUploadClient client;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::Ok);
  EXPECT_EQ(testHttp.streamedRequests, 1U);
  EXPECT_EQ(Storage.files.at(PATH), testHttp.body);
}

TEST_F(ClippingDownloadTransport, RejectsOversizeAndIncompleteBodies) {
  StatsUploadClient client;
  testHttp.body.assign(LIMIT + 1, 'x');
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
  EXPECT_LE(Storage.files.at(PATH).size(), LIMIT);
  testHttp.body = "{partial";
  testHttp.complete = false;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
}

TEST_F(ClippingDownloadTransport, RejectsStorageFailuresAndReleasesFile) {
  StatsUploadClient client;
  testHttp.body = "reply";
  failBookmarkWriteOpen = true;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
  failBookmarkWriteOpen = false;
  maxBookmarkWriteBytes = 2;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
  maxBookmarkWriteBytes = -1;
  failBookmarkSync = true;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
  failBookmarkSync = false;
  failBookmarkClose = true;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::InvalidResponse);
}

TEST_F(ClippingDownloadTransport, PreservesHttpFailureResults) {
  StatsUploadClient client;
  for (const auto [status, expected] : {std::pair{-1, Result::Network},
                                        {401, Result::Auth},
                                        {404, Result::Unsupported},
                                        {405, Result::Unsupported},
                                        {500, Result::Server}}) {
    testHttp.status = status;
    EXPECT_EQ(client.get("/clippings", PATH, LIMIT), expected);
  }
}

TEST_F(ClippingDownloadTransport, RetainsTlsMemoryFloors) {
  StatsUploadClient client;
  ESP.free = 34999;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::LowMemory);
  ESP.free = 45000;
  ESP.largest = 19999;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::LowMemory);
  EXPECT_EQ(testHttp.streamedRequests, 0U);
}

TEST_F(ClippingDownloadTransport, RejectsInvalidServerUrl) {
  testHttp.validUrl = false;
  StatsUploadClient client;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::Network);
  EXPECT_EQ(testHttp.streamedRequests, 0U);
}

TEST_F(ClippingDownloadTransport, KeepsHttpCodesForFailureDetails) {
  StatsUploadClient client;
  char detail[96];
  testHttp.status = 503;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::Server);
  EXPECT_EQ(StatsUploadClient::lastHttpCode, 503);
  EXPECT_STREQ(StatsUploadClient::formatResult(detail, sizeof(detail), Result::Server, 503), "Server error (HTTP 503)");
  ESP.free = 1;
  EXPECT_EQ(client.get("/clippings", PATH, LIMIT), Result::LowMemory);
  EXPECT_EQ(StatsUploadClient::lastHttpCode, 0);  // never an earlier request's status
  EXPECT_STREQ(StatsUploadClient::formatResult(detail, sizeof(detail), Result::InvalidResponse, 0),
               "Invalid sync data");
}

TEST_F(ClippingDownloadTransport, CounterUploadsNeedTheServerToConfirmCounterIds) {
  using Counters = StatsUploadClient::Counters;
  StatsUploadClient client;
  testHttp.body = R"({"until":1,"accepted":2})";
  EXPECT_EQ(client.putCounters(Counters::Books, "{}", 2), Result::InvalidResponse);
  EXPECT_EQ(testCredentials.counterIds, SyncServerSupport::UNKNOWN);
  testHttp.body = R"({"until":1,"accepted":2,"counter_ids":1})";
  EXPECT_EQ(client.putCounters(Counters::Books, "{}", 2), Result::Ok);
  EXPECT_EQ(testHttp.urls.back(), "https://sync.test/api/v1/stats/counters/books");
  EXPECT_EQ(testCredentials.counterIds, SyncServerSupport::SUPPORTED);
  // Gone for a moment: never the older API, which would count the reading twice.
  testHttp.missing = "/counters/";
  EXPECT_EQ(client.putCounters(Counters::Books, "{}", 2), Result::Server);
  EXPECT_EQ(testHttp.urls.size(), 3U);
  client.close();
}

TEST_F(ClippingDownloadTransport, OlderServersKeepGettingCountersThroughTheOlderApi) {
  using Counters = StatsUploadClient::Counters;
  StatsUploadClient client;
  testHttp.missing = "/api/";  // no stats API at all: decides nothing about IDs
  EXPECT_EQ(client.putCounters(Counters::Global, "{}", 0), Result::Unsupported);
  EXPECT_EQ(testCredentials.counterIds, SyncServerSupport::UNKNOWN);
  testHttp.missing = "/counters/";
  testHttp.body = R"({"until":1})";
  EXPECT_EQ(client.putCounters(Counters::Global, "{}", 0), Result::Ok);
  EXPECT_EQ(testHttp.urls.back(), "https://sync.test/api/v1/stats/global");
  EXPECT_EQ(testCredentials.counterIds, SyncServerSupport::UNSUPPORTED);
  // Also once the server takes IDs: this reading is already in the older counters.
  testHttp.missing.clear();
  testHttp.urls.clear();
  EXPECT_EQ(client.putCounters(Counters::Global, "{}", 0), Result::Ok);
  EXPECT_EQ(testHttp.urls, std::vector<std::string>{"https://sync.test/api/v1/stats/global"});
  client.close();
}
