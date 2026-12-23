#pragma once

#include <cstdint>
#include <string>

#include "util/WorkerTask.h"

class GfxRenderer;

namespace SleepCoverAssets {

// Makes the covers the chosen sleep screen needs for an open TXT or XTC book,
// on a worker with its own copy of the book, once a page has been up for a while.
class BackgroundPreparation {
  WorkerTask task;
  std::string bookPath;
  bool attempted = false;
  bool uncollected = false;

  static void run(void* self);

 public:
  ~BackgroundPreparation() { finish(); }
  // Reader loop. True once, when the worker is done.
  bool poll(const std::string& path, uint32_t pageShownAtMs);
  // Waits for a started worker. True when poll() had not reported it yet.
  bool finish();
};

bool prepareFullCoverForPath(const std::string& bookPath, bool cropped, const GfxRenderer* renderer = nullptr,
                             bool imageLevels = false);
bool prepareMinimalCoverForPath(const std::string& bookPath, const GfxRenderer* renderer = nullptr);
bool prepareDashboardCoverForPath(const std::string& bookPath, const GfxRenderer* renderer = nullptr);

std::string reusableCoverPathFor(const std::string& bookPath);
std::string cachedCoverPathFor(const std::string& bookPath, bool cropped, bool imageLevels = false);
std::string cachedMinimalCoverPathFor(const std::string& bookPath);
std::string cachedDashboardCoverPathFor(const std::string& bookPath);

}  // namespace SleepCoverAssets
