#include "UsbProgressSync.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <KOReaderSyncClient.h>
#include <Logging.h>
#include <Memory.h>
#include <ProgressMapper.h>
#include <Utf8.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "activities/home/RecentBookProgress.h"
#include "activities/reader/EpubReaderUtils.h"
#include "activities/reader/KOReaderSyncActivity.h"
#include "network/ReadingSyncUpload.h"
#include "sync/SyncParked.h"
#include "sync/SyncPending.h"
#include "util/FolderBookIterator.h"

namespace UsbProgressSync {
bool readerId(char* out, const size_t capacity) { return KOReaderSyncClient::readerId(out, capacity); }

namespace {
void fail(JsonDocument& response, const char* error) {
  LOG_ERR("USBSync", "%s", error);
  response.clear();
  response["error"] = error;
}

bool matchesConfiguredAccount(JsonVariantConst request) {
  std::string server = KOREADER_STORE.getBaseUrl();
  while (!server.empty() && server.back() == '/') server.pop_back();
  return server == (request["server"] | "") && KOREADER_STORE.getUsername() == (request["username"] | "");
}

// USB can use a different account from the reader. Only retire the configured
// account's queued/parked state when both server and username agree.
void settle(JsonVariantConst request, JsonDocument& response, const std::string& path, const std::string& id) {
  response["settled"] = false;
  if (!KOREADER_STORE.hasCredentials() || !matchesConfiguredAccount(request)) return;
  if (!SyncParked::remove(id) || !SyncPending::clearExisting(path, SyncPending::PROGRESS_BIT)) {
    LOG_ERR("USBSync", "Cannot settle previous sync state");
    response["settlement_error"] = true;
    return;
  }
  response["settled"] = true;
}

// A logical snapshot, independent of which crash-safe progress slot won.
uint32_t revision(const EpubReaderUtils::Progress& progress) {
  progress_record::Fields fields{static_cast<uint16_t>(progress.spineIndex),
                                 static_cast<uint16_t>(progress.pageNumber),
                                 static_cast<uint16_t>(progress.pageCount),
                                 progress.hasPageCount,
                                 progress.visibleTextOffset,
                                 progress.hasVisibleTextOffset};
  uint8_t bytes[progress_record::RECORD_BYTES];
  progress_record::encode(fields, 0, bytes);
  return progress_record::crc32(bytes, 16);
}

bool validPath(const std::string& path) {
  if (path.empty() || path.size() > 255 || path.front() != '/' || !FsHelpers::hasEpubExtension(path)) return false;
  // Do not expose internal/hidden files through the progress API.
  for (size_t at = 0; at < path.size(); ++at) {
    if (static_cast<unsigned char>(path[at]) < 32 || path[at] == '\\' ||
        (path[at] == '/' && at + 1 < path.size() && path[at + 1] == '.'))
      return false;
  }
  // normalisePath returns a relative path, even when its input starts with '/'.
  return FsHelpers::normalisePath(path) == std::string_view(path).substr(1);
}

bool hasUsablePagination(const EpubReaderUtils::Progress& saved) {
  return saved.hasPageCount && saved.pageCount > 0 && saved.pageNumber >= 0 && saved.pageNumber < saved.pageCount &&
         saved.spineIndex >= 0;
}

// The iterator closes its SD handles between steps.
std::unique_ptr<FolderBookIterator> cardBooks;
uint32_t nextPage = 0;
uint32_t lastPageAt = 0;

void resetBookList() {
  cardBooks.reset();
  nextPage = 0;
}

void books(JsonVariantConst request, JsonDocument& response) {
  if (!request["cursor"].is<uint32_t>()) return fail(response, "invalid_cursor");
  const auto cursor = request["cursor"].as<uint32_t>();
  if (cursor == 0) {
    resetBookList();
    cardBooks = makeUniqueNoThrow<FolderBookIterator>("/");
    if (!cardBooks) return fail(response, "low_memory");
  } else if (cursor != nextPage) {
    return fail(response, "invalid_cursor");
  }

  auto entries = response["books"].to<JsonArray>();
  std::string path;
  bool done = false;
  // Let the computer ask for the next batch when the card is slow, after at least one step.
  constexpr uint32_t PAGE_BUDGET_MS = 100;
  const auto pageStarted = millis();
  for (unsigned step = 0; step < 32 && entries.size() < 4 && !done; ++step) {
    if (step && millis() - pageStarted >= PAGE_BUDGET_MS) break;
    const auto result = cardBooks->next(path);
    if (result == FolderBookIterator::Result::Error) {
      resetBookList();
      return fail(response, "book_scan_failed");
    }
    done = result == FolderBookIterator::Result::Done;
    if (result != FolderBookIterator::Result::Book || !validPath(path)) continue;
    EpubReaderUtils::Progress progress;
    // Only looks: a card from CrossInk is copied book by book as each one is synced or opened.
    const auto cache = Epub::existingCachePathForFilePath(path, "/.crossdink");
    if (!EpubReaderUtils::loadProgressFromCachePath("USBSync", cache, progress) || !hasUsablePagination(progress))
      continue;
    entries.add(path);
  }
  response["next"] = cursor + 1;
  response["done"] = done;
  if (done) {
    resetBookList();
  } else {
    nextPage = cursor + 1;
    lastPageAt = millis();
  }
}

}  // namespace

void expireBookList(bool onHome) {
  if (nextPage && (!onHome || millis() - lastPageAt >= 30000)) resetBookList();
}

void handle(JsonVariantConst request, JsonDocument& response, GfxRenderer& renderer) {
  const char* op = request["op"] | "";
  if (strcmp(op, "books") == 0) return books(request, response);
  const bool exporting = strcmp(op, "export") == 0;
  const bool comparing = strcmp(op, "compare") == 0;
  if (!exporting && !comparing && strcmp(op, "apply") != 0 && strcmp(op, "settle") != 0)
    return fail(response, "unknown_operation");
  const std::string path = request["path"] | "";
  if (!validPath(path) || !Storage.exists(path.c_str())) return fail(response, "invalid_book");
  EpubReaderUtils::Progress saved;
  const std::string cache = Epub::resolveCachePathForFilePath(path, "/.crossdink");
  const bool hasSaved = EpubReaderUtils::loadProgressFromCachePath("USBSync", cache, saved);
  const bool allowRecovery = request["allow_recovery"].as<bool>();
  if (!hasSaved && !allowRecovery) return fail(response, "no_saved_progress");
  const bool usableSaved = hasSaved && hasUsablePagination(saved);
  // Same matching preference as Wi-Fi sync, without exporting any credentials.
  const auto method = KOREADER_STORE.getMatchMethod();
  const auto id = method == DocumentMatchMethod::FILENAME ? KOReaderDocumentId::calculateFromFilename(path)
                                                          : KOReaderDocumentId::calculate(path);
  if (id.empty()) return fail(response, "document_id_failed");
  char reader[32];
  if (!readerId(reader, sizeof(reader))) return fail(response, "device_id_failed");
  const uint32_t snapshot = hasSaved ? revision(saved) : 0;
  if (!exporting &&
      (!request["revision"].is<uint32_t>() || request["revision"].as<uint32_t>() != snapshot ||
       (allowRecovery && (!request["has_saved"].is<bool>() || request["has_saved"].as<bool>() != hasSaved)) ||
       id != (request["document"] | "") || strcmp(reader, request["device_id"] | "") != 0))
    return fail(response, "reader_changed");

  if (strcmp(op, "settle") == 0) {
    if (!usableSaved) return fail(response, "invalid_saved_progress");
    settle(request, response, path, id);
    return;
  }

  if (exporting) {
    response["document"] = id;
    response["revision"] = snapshot;
    response["device_id"] = reader;
    response["match_method"] = method == DocumentMatchMethod::FILENAME ? "filename" : "binary";
    if (allowRecovery) response["has_saved"] = hasSaved;
    if (allowRecovery && !usableSaved) {
      response["local_unavailable"] = true;
      return;
    }
    KOReaderProgress progress{};
    bool localUnavailable = false;
    if (!ReadingSyncUpload::prepareProgress(path, progress, &localUnavailable)) {
      if (allowRecovery && localUnavailable) {
        response["local_unavailable"] = true;
        return;
      }
      return fail(response, "position_mapping_failed");
    }
    if (progress.progress.size() > MAX_LOCATOR_BYTES) return fail(response, "position_mapping_failed");
    response["document"] = progress.document;
    response["progress"] = progress.progress;
    response["percentage"] = progress.percentage;
    response["device"] = progress.device;
    if (progress.position) {
      const auto& rich = *progress.position;
      auto pos = response["position"].to<JsonObject>();
      pos["pctQ"] = rich.pctQ;
      pos["spine"] = rich.spineIndex;
      pos["page"] = rich.pageNumber;
      pos["pages"] = rich.totalPages;
      if (rich.paragraphIndex) pos["para"] = *rich.paragraphIndex;
      if (!rich.xpath.empty() && rich.xpath.size() <= 120) pos["xpath"] = rich.xpath;
    }
    if (progress.metadata) {
      for (auto* text : {&progress.metadata->title, &progress.metadata->authors}) {
        text->resize(utf8SafeTruncateBuffer(text->c_str(), std::min<size_t>(text->size(), 255)));
      }
      auto metadata = response["metadata"].to<JsonObject>();
      metadata["filename"] = progress.metadata->filename;
      metadata["title"] = progress.metadata->title;
      metadata["authors"] = progress.metadata->authors;
    }
    return;
  }

  const auto local = request["local_percentage"];
  if (comparing && !local.isNull() &&
      (!local.is<float>() || !std::isfinite(local.as<float>()) || local.as<float>() < 0 || local.as<float>() > 1))
    return fail(response, "invalid_saved_progress");
  const char* xpath = request["progress"] | "";
  const float percentage = request["percentage"].as<float>();
  if (strlen(xpath) > MAX_LOCATOR_BYTES || !request["percentage"].is<float>() || !std::isfinite(percentage) ||
      percentage < 0 || percentage > 1)
    return fail(response, "invalid_remote_progress");
  if (comparing && usableSaved && !local.isNull() && request["same_locator"].as<bool>() &&
      KOReaderSyncActivity::sameReadingProgress(local.as<float>(), percentage)) {
    response["choice"] = "match";
    return;
  }

  // Mapping requires shared ownership, as in ReadingSyncUpload. One EPUB lives
  // for this explicit request; its existing loader owns the metadata buffers.
  std::shared_ptr<Epub> epub = makeUniqueNoThrow<Epub>(path, "/.crossdink");
  if (!epub) return fail(response, "low_memory");
  if (allowRecovery) epub->setupCacheDir();
  if (!epub->load(true, true, Epub::XLocationLoadMode::Immediate, true)) return fail(response, "book_load_failed");
  const bool recovering = !usableSaved || saved.spineIndex >= epub->getSpineItemsCount();
  if (recovering && !allowRecovery) return fail(response, "invalid_saved_progress");

  KOReaderProgress remote{};
  remote.progress = xpath;
  remote.percentage = percentage;
  const auto pos = request["position"].as<JsonObjectConst>();
  if (KOREADER_STORE.supportsRichProgress() && pos["pctQ"].is<uint32_t>() && pos["pctQ"].as<uint32_t>() <= 1000000 &&
      pos["spine"].is<uint16_t>() && pos["page"].is<uint16_t>() && pos["pages"].is<uint16_t>() &&
      pos["pages"].as<uint16_t>() > 0 && pos["page"].as<uint16_t>() < pos["pages"].as<uint16_t>()) {
    auto& rich = remote.position.emplace();
    rich.pctQ = pos["pctQ"].as<uint32_t>();
    rich.spineIndex = pos["spine"].as<uint16_t>();
    rich.pageNumber = pos["page"].as<uint16_t>();
    rich.totalPages = pos["pages"].as<uint16_t>();
    if (pos["para"].is<uint16_t>()) rich.paragraphIndex = pos["para"].as<uint16_t>();
    const char* richXPath = pos["xpath"] | "";
    if (strlen(richXPath) <= 120) rich.xpath = richXPath;
  }
  // Reuse Wi-Fi's mapping and section-cache refinement, including optimized EPUBs.
  // A book without usable local pagination can only be restored from a content coordinate.
  CrossPointPosition mapped{};
  if (!KOReaderSyncActivity::mapRemoteProgress(epub, renderer, remote, method, recovering ? 0 : saved.spineIndex,
                                               recovering ? 1 : saved.pageCount, mapped, recovering) ||
      mapped.spineIndex < 0 || mapped.spineIndex >= epub->getSpineItemsCount()) {
    return fail(response, "position_mapping_failed");
  }
  if (comparing) {
    if (recovering || local.isNull()) {
      response["choice"] = "ask";
    } else if (KOReaderSyncActivity::sameReadingProgress(local.as<float>(), remote.percentage)) {
      response["choice"] = "match";
    } else if (KOREADER_STORE.getSyncBehavior() == KOReaderSyncBehavior::SMART) {
      response["choice"] = local.as<float>() > remote.percentage ? "reader" : "server";
    } else {
      response["choice"] = "ask";
    }
    return;
  }
  const int pages = std::max(mapped.totalPages, mapped.pageNumber + 1);
  const auto offset = mapped.hasVisibleTextOffset ? std::optional<uint32_t>(mapped.visibleTextOffset) : std::nullopt;
  if (!EpubReaderUtils::saveProgress(*epub, mapped.spineIndex, mapped.pageNumber, pages, offset)) {
    return fail(response, "save_failed");
  }
  RecentBookProgress::saveCachedEpubPercent(*epub, mapped.spineIndex, mapped.pageNumber, pages);
  response["applied"] = true;
  settle(request, response, path, id);
}
}  // namespace UsbProgressSync
