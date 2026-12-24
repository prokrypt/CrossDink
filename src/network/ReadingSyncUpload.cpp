#include "ReadingSyncUpload.h"

#include <ArduinoJson.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <I18n.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Logging.h>
#include <Memory.h>
#include <ProgressMapper.h>
#include <Xtc.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "ClippingsUpload.h"
#include "CrossPointSettings.h"
#include "activities/reader/BookStatsTracking.h"
#include "activities/reader/DailyReadingStats.h"
#include "activities/reader/EpubReaderUtils.h"
#include "activities/reader/ReadingSessionJournal.h"
#include "activities/reader/StatsUploadPayload.h"
#include "sync/BookSyncFile.h"

bool ReadingSyncUpload::prepareProgress(const std::string& path, KOReaderProgress& progress, bool* localUnavailable) {
  if (localUnavailable) *localUnavailable = false;
  if (!FsHelpers::hasEpubExtension(path)) return false;
  // ProgressMapper requires shared ownership. Release the whole EPUB before TLS.
  std::shared_ptr<Epub> epub = makeUniqueNoThrow<Epub>(path, "/.crossdink");
  if (!epub) {
    LOG_ERR("ReadingSync", "Cannot allocate EPUB for saved progress");
    return false;
  }
  EpubReaderUtils::Progress saved;
  const bool loaded = EpubReaderUtils::loadProgress(*epub, saved);
  if (loaded && !epub->load(false, true, Epub::XLocationLoadMode::Immediate, true)) return false;
  if (!loaded || saved.spineIndex < 0 || saved.spineIndex >= epub->getSpineItemsCount() || !saved.hasPageCount ||
      saved.pageCount < 1 || saved.pageNumber >= saved.pageCount) {
    if (localUnavailable) *localUnavailable = true;
    LOG_DBG("ReadingSync", "Skipping book without usable saved progress: %s", path.c_str());
    return false;
  }
  CrossPointPosition position{saved.spineIndex, saved.pageNumber, saved.pageCount};
  position.visibleTextOffset = saved.visibleTextOffset;
  position.hasVisibleTextOffset = saved.hasVisibleTextOffset;
  const auto method = KOREADER_STORE.getMatchMethod();
  const auto mapped =
      ProgressMapper::toKOReader(epub, position,
                                 method == DocumentMatchMethod::FILENAME ? PositionCoordinateSpace::SourceDocument
                                                                         : PositionCoordinateSpace::CurrentDocument);
  if (!mapped.valid || mapped.xpath.empty() || !std::isfinite(mapped.percentage) || mapped.percentage < 0 ||
      mapped.percentage > 1)
    return false;
  progress = {};
  progress.document = BookSyncFile::documentId(path);
  if (progress.document.empty()) return false;
  progress.progress = mapped.xpath;
  progress.percentage = mapped.percentage;
  progress.device = SETTINGS.getEffectiveDeviceName();
  if (KOREADER_STORE.getSendMetadata()) {
    progress.metadata.emplace();
    progress.metadata->filename = path.substr(path.find_last_of('/') + 1);
    progress.metadata->title = epub->getTitle();
    progress.metadata->authors = epub->getAuthor();
    progress.metadata->loadExtended(*epub);
  }
  if (KOREADER_STORE.supportsRichProgress()) {
    KOReaderRichPosition rich;
    rich.pctQ = static_cast<uint32_t>(mapped.percentage * 1000000.0f + 0.5f);
    rich.spineIndex = saved.spineIndex;
    rich.pageNumber = saved.pageNumber;
    rich.totalPages = saved.pageCount;
    rich.xpath = mapped.xpath;
    progress.position = std::move(rich);
  }
  return true;
}

namespace {
const char* globalStepLabel(const ReadingSyncUpload::GlobalStatsStep step) {
  using Step = ReadingSyncUpload::GlobalStatsStep;
  switch (step) {
    case Step::Setup:
      return tr(STR_SYNC_STATS_SETUP);
    case Step::Totals:
      return tr(STR_SYNC_STATS_TOTALS);
    case Step::Daily:
      return tr(STR_SYNC_STATS_DAILY);
    case Step::Sessions:
      return tr(STR_STATS_SESSIONS_LBL);
    case Step::Streak:
      return tr(STR_STATS_READING_STREAK_LBL);
    default:
      return "";
  }
}

StatsUploadClient::Result globalOutcome(const StatsUploadClient::Result result,
                                        const ReadingSyncUpload::GlobalStatsStep step,
                                        ReadingSyncUpload::GlobalStatsStep* failedStep) {
  const bool incomplete = !StatsUploadClient::settled(result);
  if (failedStep) *failedStep = incomplete ? step : ReadingSyncUpload::GlobalStatsStep::None;
  if (incomplete) LOG_ERR("ReadingSync", "All-time stats stopped: %s (result %d)", globalStepLabel(step), int(result));
  return result;
}
}  // namespace

StatsUploadClient::Result ReadingSyncUpload::globalStats(GlobalStatsStep* failedStep) {
  StatsUploadClient::lastHttpCode = 0;
  using Result = StatsUploadClient::Result;
  if (failedStep) *failedStep = GlobalStatsStep::None;
  if (!SETTINGS.shouldTrackReadingStats()) return Result::Skipped;
  // Existing fixed 1536-byte upload buffer stays off the small task stack.
  auto payload = makeUniqueNoThrow<char[]>(StatsUploadPayload::CAPACITY);
  char deviceId[32];
  if (!payload || !StatsUploadClient::deviceId(deviceId, sizeof(deviceId)))
    return globalOutcome(Result::LowMemory, GlobalStatsStep::Setup, failedStep);
  StatsUploadClient client;
  return globalStats(client, payload.get(), StatsUploadPayload::CAPACITY, deviceId, failedStep);
}

StatsUploadClient::Result ReadingSyncUpload::globalStats(StatsUploadClient& client, char* payload, size_t capacity,
                                                         const char* deviceId, GlobalStatsStep* failedStep) {
  StatsUploadClient::lastHttpCode = 0;
  using Result = StatsUploadClient::Result;
  if (failedStep) *failedStep = GlobalStatsStep::None;
  if (!SETTINGS.shouldTrackReadingStats()) return Result::Skipped;
  GlobalReadingStats global;
  // Nothing read yet on this device: still fetch the account's calendar.
  if (!GlobalReadingStats::loadForUpload(global))
    return globalOutcome(client.downloadStreak(), GlobalStatsStep::Streak, failedStep);
  StatsCounterId counterId;
  if (!GlobalReadingStats::counterId(counterId) ||
      !StatsUploadPayload::global(payload, capacity, deviceId, global, counterId))
    return globalOutcome(Result::InvalidResponse, GlobalStatsStep::Totals, failedStep);
  auto result = client.putCounters(StatsUploadClient::Counters::Global, payload, 0);
  if (result != Result::Ok) return globalOutcome(result, GlobalStatsStep::Totals, failedStep);
  struct UploadContext {
    StatsUploadClient& client;
    char* payload;
    size_t capacity;
    const char* deviceId;
    const GlobalReadingStats& global;
    const StatsCounterId& counterId;
    StatsCounterId dailyCounterId;
    Result result = Result::Ok;
  } context{client, payload, capacity, deviceId, global, counterId};
  if (!DailyReadingStats::counterId(context.dailyCounterId))
    return globalOutcome(Result::InvalidResponse, GlobalStatsStep::Daily, failedStep);
  const bool complete = DailyReadingStats::uploadPending(
      [](void* opaque, uint32_t day, uint32_t seconds) {
        auto& ctx = *static_cast<UploadContext*>(opaque);
        if (!StatsUploadPayload::global(ctx.payload, ctx.capacity, ctx.deviceId, ctx.global, ctx.counterId, day,
                                        seconds, ctx.dailyCounterId)) {
          ctx.result = Result::InvalidResponse;
          return false;
        }
        ctx.result = ctx.client.putCounters(StatsUploadClient::Counters::Global, ctx.payload, 0, true);
        return ctx.result == Result::Ok;
      },
      &context);
  result = context.result;
  if (!complete && result == Result::Ok) {
    StatsUploadClient::lastHttpCode = 0;
    result = Result::InvalidResponse;
  }
  if (!complete) LOG_ERR("ReadingSync", "Daily counter upload incomplete");
  if (complete) {
    ReadingStatsDateTime local;
    if (getCurrentLocalDailyReadingDateTime(local) && !DailyReadingStats::pruneSyncedMonths(local.date))
      LOG_ERR("ReadingSync", "Synced monthly history cleanup deferred");
  }
  if (result != Result::Ok) return globalOutcome(result, GlobalStatsStep::Daily, failedStep);
  const bool sessionsComplete = ReadingSessionJournal::uploadPending(
      [](void* opaque, const ReadingSessionJournal::Record& record) {
        auto& ctx = *static_cast<UploadContext*>(opaque);
        const auto progressText = [](char (&out)[5], int16_t value) {
          if (value == ReadingSessionJournal::UNKNOWN_PROGRESS) {
            strcpy(out, "null");
          } else {
            snprintf(out, sizeof(out), "%u", static_cast<unsigned>(value));
          }
        };
        char start[5];
        char end[5];
        progressText(start, record.startProgressPermille);
        progressText(end, record.endProgressPermille);
        // Two rows of at most 88 bytes plus the brackets and key.
        char daily[208] = "";
        size_t used = 0;
        for (uint8_t i = 0; i < record.dailyProgressCount; ++i) {
          const auto& point = record.dailyProgress[i];
          ReadingStatsDate date;
          readingStatsDateFromDayIndex(point.day, date);  // The journal hands over valid dates only.
          used += snprintf(daily + used, sizeof(daily) - used,
                           "%s{\"date\":\"%04u-%02u-%02u\",\"start_progress_permille\":%d,"
                           "\"end_progress_permille\":%d}%s",
                           i == 0 ? ",\"daily_progress\":[" : ",", static_cast<unsigned>(date.year),
                           static_cast<unsigned>(date.month), static_cast<unsigned>(date.day), point.startPermille,
                           point.endPermille, i + 1 == record.dailyProgressCount ? "]" : "");
        }
        const int n =
            snprintf(ctx.payload, ctx.capacity,
                     "{\"device_id\":\"%s\",\"items\":[{\"session_id\":\"%s\",\"document\":\"%s\","
                     "\"started_at\":%llu,\"ended_at\":%llu,\"seconds\":%lu,\"utc_offset_minutes\":%d,"
                     "\"start_progress_permille\":%s,\"end_progress_permille\":%s%s}]}",
                     ctx.deviceId, record.id, record.document, static_cast<unsigned long long>(record.startedAt),
                     static_cast<unsigned long long>(record.endedAt), static_cast<unsigned long>(record.seconds),
                     int(record.utcOffsetMinutes), start, end, daily);
        if (n < 0 || size_t(n) >= ctx.capacity) {
          StatsUploadClient::lastHttpCode = 0;
          ctx.result = Result::InvalidResponse;
          return false;
        }
        ctx.result = ctx.client.put("/api/v1/stats/sessions", ctx.payload, 0, false, record.id);
        return ctx.result == Result::Ok;
      },
      &context);
  if (!sessionsComplete) LOG_ERR("ReadingSync", "Reading session upload incomplete");
  if (!sessionsComplete && context.result == Result::Ok) {
    StatsUploadClient::lastHttpCode = 0;
    context.result = Result::InvalidResponse;
  }
  if (context.result != Result::Ok) return globalOutcome(context.result, GlobalStatsStep::Sessions, failedStep);
  const auto downloaded = client.downloadStreak();
  if (StatsUploadClient::failed(downloaded)) return globalOutcome(downloaded, GlobalStatsStep::Streak, failedStep);
  return Result::Ok;
}

bool ReadingSyncUpload::loadBookStats(const std::string& path, BookReadingStats& stats) {
  if (!SETTINGS.shouldTrackReadingStats()) return false;
  // XTC books keep stats in their own cache folder; they have no KOReader position.
  const auto cache = FsHelpers::hasXtcExtension(path) ? Xtc(path, "/.crossdink").getCachePath()
                                                      : Epub::resolveCachePathForFilePath(path, "/.crossdink");
  return BookStatsTracking::isBookEnabled(cache) && BookReadingStats::loadForUpload(cache, stats);
}

bool ReadingSyncUpload::canSyncReadingStats() {
  return KOREADER_STORE.hasCredentials() && KOREADER_STORE.getServerSupport() == SyncServerSupport::SUPPORTED &&
         KOREADER_STORE.getSyncStats() && SETTINGS.shouldTrackReadingStats();
}

bool ReadingSyncUpload::canSyncClippings() {
  return KOREADER_STORE.hasCredentials() && KOREADER_STORE.getServerSupport() == SyncServerSupport::SUPPORTED &&
         KOREADER_STORE.getSyncClippings();
}

bool ReadingSyncUpload::canSendFinishedTitles() {
  return KOREADER_STORE.getSendMetadata() && KOREADER_STORE.supportsRichProgress();
}

void ReadingSyncUpload::resolveFinishedDate(const std::string& path, BookReadingStats& stats) {
  if (stats.ensureFinishedDate() && !stats.save(BookSyncFile::cachePathFor(path)))
    LOG_ERR("ReadingSync", "Could not save the finish date: %s", path.c_str());
}

StatsUploadClient::Result ReadingSyncUpload::finishedTitle(StatsUploadClient& client, const std::string& path,
                                                           const std::string& document) {
  using Result = StatsUploadClient::Result;
  StatsUploadClient::lastHttpCode = 0;
  if (!canSendFinishedTitles()) return Result::Skipped;
  std::string title, author;
  if (FsHelpers::hasEpubExtension(path)) {
    auto epub = makeUniqueNoThrow<Epub>(path, "/.crossdink");
    if (!epub) {
      LOG_ERR("ReadingSync", "Cannot allocate EPUB for its title");
      return Result::LowMemory;
    }
    epub->loadMetadata(title, author);
  } else if (FsHelpers::hasXtcExtension(path)) {
    Xtc book(path, "/.crossdink");
    if (book.load()) {
      title = book.getTitle();
      author = book.getAuthor();
    }
  } else {
    return Result::Skipped;
  }
  auto payload = makeUniqueNoThrow<char[]>(StatsUploadPayload::CAPACITY);
  if (!payload) {
    LOG_ERR("ReadingSync", "Cannot allocate title upload");
    return Result::LowMemory;
  }
  JsonDocument message;
  auto item = message["items"].to<JsonArray>().add<JsonObject>();
  item["document"] = document;
  item["filename"] = path.substr(path.find_last_of('/') + 1);
  // Without a title the server shows the file name; an empty one could overwrite a known title.
  if (!title.empty()) item["title"] = title;
  if (!author.empty()) item["authors"] = author;
  const size_t size = measureJson(message);
  if (message.overflowed() || size >= StatsUploadPayload::CAPACITY ||
      serializeJson(message, payload.get(), StatsUploadPayload::CAPACITY) != size) {
    LOG_ERR("ReadingSync", "Title upload does not fit: %s", path.c_str());
    return Result::InvalidResponse;
  }
  return client.put("/api/v1/documents", payload.get(), 1);
}

StatsUploadClient::Result ReadingSyncUpload::stats(const std::string& path, const std::string& document,
                                                   const bool finishedDetails) {
  StatsUploadClient::lastHttpCode = 0;
  using Result = StatsUploadClient::Result;
  BookReadingStats book;
  if (!loadBookStats(path, book)) return Result::Skipped;
  if (finishedDetails) resolveFinishedDate(path, book);
  auto payload = makeUniqueNoThrow<char[]>(StatsUploadPayload::CAPACITY);
  char deviceId[32];
  if (!payload || !StatsUploadClient::deviceId(deviceId, sizeof(deviceId))) return Result::LowMemory;
  if (!StatsUploadPayload::book(payload.get(), StatsUploadPayload::CAPACITY, deviceId, document.c_str(), book))
    return Result::InvalidResponse;
  StatsUploadClient client;
  const auto result = client.putCounters(StatsUploadClient::Counters::Books, payload.get(), 1);
  if (result != Result::Ok || !finishedDetails || !book.isCompleted) return result;
  const auto titled = finishedTitle(client, path, document);
  return StatsUploadClient::failed(titled) ? titled : result;
}

ReadingSyncUpload::ExtrasResult ReadingSyncUpload::extras(const std::string& path, const std::string& document,
                                                          bool (*cancel)(void*), void* context,
                                                          const bool finishedDetails) {
  ExtrasResult result;
  if (KOREADER_STORE.getSyncStats()) {
    result.stats = stats(path, document, finishedDetails);
    result.statsHttpCode = StatsUploadClient::lastHttpCode;
  }
  // These independent snapshots must still be attempted after a stats failure.
  // Clippings are EPUB-only; XTC books never save any.
  if (KOREADER_STORE.getSyncClippings() && FsHelpers::hasEpubExtension(path)) {
    result.clippings = ClippingsUpload::sync(path, document, cancel, context);
    result.clippingsHttpCode = StatsUploadClient::lastHttpCode;
  }
  LOG_INF("ReadingSync", "Extras: stats=%d clippings=%d", static_cast<int>(result.stats),
          static_cast<int>(result.clippings));
  return result;
}

namespace {
const char* unavailableLabel(const bool clippings) {
  if (KOREADER_STORE.getServerSupport() == SyncServerSupport::UNSUPPORTED) return tr(STR_NOT_SUPPORTED);
  const bool enabled = clippings ? KOREADER_STORE.getSyncClippings() : KOREADER_STORE.getSyncStats();
  return enabled ? nullptr : tr(STR_STATE_OFF);
}
}  // namespace

const char* ReadingSyncUpload::statusLabel(const StatsUploadClient::Result result, const bool clippings) {
  const char* unavailable = unavailableLabel(clippings);
  return unavailable ? unavailable : StatsUploadClient::resultString(result);
}

const char* ReadingSyncUpload::statusLabel(char* buffer, const size_t capacity, const StatsUploadClient::Result result,
                                           const bool clippings, const int httpCode) {
  if (!(clippings ? KOREADER_STORE.getSyncClippings() : KOREADER_STORE.getSyncStats())) return tr(STR_STATE_OFF);
  // A later unsupported request must not hide an earlier failure.
  if (StatsUploadClient::failed(result)) return StatsUploadClient::formatResult(buffer, capacity, result, httpCode);
  const char* unavailable = unavailableLabel(clippings);
  return unavailable ? unavailable : StatsUploadClient::formatResult(buffer, capacity, result, httpCode);
}

const char* ReadingSyncUpload::globalStatusLabel(char* buffer, const size_t capacity,
                                                 const StatsUploadClient::Result result, const GlobalStatsStep step,
                                                 const int httpCode) {
  char detail[96];
  const char* status = statusLabel(detail, sizeof(detail), result, false, httpCode);
  if (step == GlobalStatsStep::None || StatsUploadClient::settled(result) || !KOREADER_STORE.getSyncStats())
    return statusLabel(buffer, capacity, result, false, httpCode);
  snprintf(buffer, capacity, tr(STR_SYNC_STATS_STEP_STATUS_FORMAT), globalStepLabel(step), status);
  return buffer;
}

const char* ReadingSyncUpload::countLabel(char* buffer, const size_t capacity, const uint32_t ok, const uint32_t failed,
                                          const bool clippings) {
  const char* unavailable = unavailableLabel(clippings);
  if (unavailable && failed == 0) return unavailable;
  if (failed == 0)
    snprintf(buffer, capacity, "%u", static_cast<unsigned>(ok));
  else
    snprintf(buffer, capacity, "%u (%u %s)", static_cast<unsigned>(ok), static_cast<unsigned>(failed),
             tr(STR_FAILED_LOWER));
  return buffer;
}

const char* ReadingSyncUpload::failureHeading(const bool progress, const bool stats, const bool clippings) {
  if (progress + stats + clippings != 1) return tr(STR_SYNC_FAILED_MSG);
  return progress ? tr(STR_PROGRESS_SYNC_FAILED) : stats ? tr(STR_STATS_SYNC_FAILED) : tr(STR_CLIPPINGS_SYNC_FAILED);
}

std::string ReadingSyncUpload::displayName(const std::string& bookPath) {
  const size_t start = bookPath.find_last_of('/') + 1;
  const size_t dot = bookPath.find_last_of('.');
  return bookPath.substr(start, dot != std::string::npos && dot > start ? dot - start : std::string::npos);
}
