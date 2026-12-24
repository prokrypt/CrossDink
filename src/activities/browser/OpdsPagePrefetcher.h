#pragma once

#include <Print.h>

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

#include "OpdsPageCache.h"
#include "network/HttpDownloader.h"
#include "util/WorkerTask.h"

namespace freeink {
class SecureHttpClient;
}

/**
 * Downloads one OPDS feed page on a background task (core 0) so the next page
 * is ready in PSRAM before the user asks for it.
 *
 * Single job at a time. The main loop owns the object and must not start a
 * second network request while a job runs: cancel()/join() first. join() and
 * the destructor block until the task has exited, so the object can then be
 * destroyed safely. HttpDownloader and the TLS stack are never used from two
 * tasks at once because every foreground fetch joins this job first.
 */
class OpdsPagePrefetcher {
 public:
  struct Request {
    std::string url;
    std::string username;
    std::string password;
    std::string authorizationOrigin;
    std::vector<HttpDownloader::Header> headers;  // sent only to authorizationOrigin
    // The activity's kept-alive feed connection (may be null). The task owns
    // it until join(); the main loop never touches it while a job runs.
    freeink::SecureHttpClient* connection = nullptr;
  };

  OpdsPagePrefetcher() = default;
  ~OpdsPagePrefetcher();
  OpdsPagePrefetcher(const OpdsPagePrefetcher&) = delete;
  OpdsPagePrefetcher& operator=(const OpdsPagePrefetcher&) = delete;

  // Starts downloading request.url into a PSRAM buffer capped at maxBytes.
  // Returns false when a job is still running or the task could not start.
  bool start(Request&& request, size_t maxBytes);

  // True while the background task is alive.
  bool running() const { return task.running(); }
  // Running, or finished with a page that harvestInto() has not taken yet.
  bool holdsPage() const { return running() || succeeded; }
  // Writes the bytes received since *offset to sink and advances it, while
  // the task is still appending. The page shows progressively this way:
  // the foreground fetch parses rows as they arrive. Main loop only.
  void drain(size_t& offset, Print& sink);
  // URL of the running or last finished job; stable while running.
  const std::string& url() const { return job.url; }

  void cancel() { cancelRequested.store(true, std::memory_order_release); }
  bool cancelling() const { return cancelRequested.load(std::memory_order_acquire); }
  // Blocks the caller until the background task has exited.
  void join() { task.join(); }

  // After join(): moves a successfully downloaded page into cache (see
  // OpdsPageCache::store for mayEvict). onlyIfChanged (revalidation) drops a
  // page that matches the cached copy. True when the page was stored.
  bool harvestInto(OpdsPageCache& cache, bool mayEvict = true, bool onlyIfChanged = false);
  // After the task exited: true once if the last job failed on the network
  // (not a cancel or an oversized page).
  bool takeFailure() {
    const bool failed = !running() && networkFailed;
    if (failed) networkFailed = false;
    return failed;
  }

 private:
  void run();

  Request job;
  OpdsPageBuffer page;  // guarded by pageMutex while the task runs
  std::mutex pageMutex;
  bool succeeded = false;      // written by the task before running() clears
  bool networkFailed = false;  // likewise
  std::atomic<bool> cancelRequested{false};
  WorkerTask task;
};
