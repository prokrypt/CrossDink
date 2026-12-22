#pragma once

#include <KOReaderSyncClient.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "StatsUploadClient.h"

struct BookReadingStats;

// Foreground helpers shared by reader sync and the explicit folder upload.
namespace ReadingSyncUpload {
// Only saved, mappable EPUB positions qualify. Never invent progress for an unread book.
// localUnavailable: set when the book has no usable saved position, as opposed to a mapping or I/O failure.
bool prepareProgress(const std::string& path, KOReaderProgress& progress, bool* localUnavailable = nullptr);
struct ExtrasResult {
  StatsUploadClient::Result stats = StatsUploadClient::Result::Skipped;
  StatsUploadClient::Result clippings = StatsUploadClient::Result::Skipped;
  int statsHttpCode = 0;
  int clippingsHttpCode = 0;
  bool success() const { return !StatsUploadClient::failed(stats) && !StatsUploadClient::failed(clippings); }
};
enum class GlobalStatsStep : uint8_t { None, Setup, Totals, Daily, Sessions, Streak };
// Reports the step that could not finish; success/skipped clears any previous failure.
StatsUploadClient::Result globalStats(GlobalStatsStep* failedStep = nullptr);
// Reuse the explicit stats activity's existing buffer/client rather than allocating a second pair.
StatsUploadClient::Result globalStats(StatsUploadClient& client, char* payload, size_t capacity, const char* deviceId,
                                      GlobalStatsStep* failedStep = nullptr);
// `finishedDetails` (main task only: it can save the stats file) also dates a
// finished book that has no finish date and sends its title. Books whose
// position is synced don't need it: their progress upload names them.
StatsUploadClient::Result stats(const std::string& path, const std::string& document, bool finishedDetails = false);
// Sends a finished book's title, author and file name, without a position.
// Skipped when Send Document Metadata is off, Unsupported on a server without the endpoint.
bool canSendFinishedTitles();
StatsUploadClient::Result finishedTitle(StatsUploadClient& client, const std::string& path,
                                        const std::string& document);
// Dates a finished book that was marked while the clock was unset, and saves it.
void resolveFinishedDate(const std::string& path, BookReadingStats& stats);
// A book's saved stats when there are any to send (stats tracking on for it).
// Only a stats-file existence check and one small read; never loads the book.
bool loadBookStats(const std::string& path, BookReadingStats& stats);
// Targeted upload actions appear only with credentials, a server confirmed to
// accept stats and clippings (an unknown custom server waits for Authenticate
// or a first upload), and the matching What to Sync toggle on.
bool canSyncReadingStats();
bool canSyncClippings();
ExtrasResult extras(const std::string& path, const std::string& document, bool (*cancel)(void*) = nullptr,
                    void* context = nullptr, bool finishedDetails = false);
// Shared result wording for every sync screen: "Not supported" on a progress-only
// server, "OFF" when the user turned that data off, otherwise the upload result.
const char* statusLabel(StatsUploadClient::Result result, bool clippings);
const char* statusLabel(char* buffer, size_t capacity, StatsUploadClient::Result result, bool clippings, int httpCode);
// All-time result includes the failed step, using caller-owned bounded storage.
const char* globalStatusLabel(char* buffer, size_t capacity, StatsUploadClient::Result result, GlobalStatsStep step,
                              int httpCode = 0);
// Bulk variant: "3" or "3 (1 failed)", with the same OFF / Not supported states.
const char* countLabel(char* buffer, size_t capacity, uint32_t ok, uint32_t failed, bool clippings);
// Heading for a book that failed to sync: names the part that failed
// ("Progress sync failed"), or "Sync failed" when several (or none known) did.
const char* failureHeading(bool progress, bool stats, bool clippings);
// The book's file name without folder or extension, for failure screens that
// have no EPUB metadata loaded.
std::string displayName(const std::string& bookPath);
}  // namespace ReadingSyncUpload
