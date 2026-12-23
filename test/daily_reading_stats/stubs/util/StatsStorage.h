#pragma once
#include <string>

#include "StatsCounterId.h"
// Identity: these suites test the folders' contents; test/stats_storage tests the per-reader paths.
namespace StatsStorage {
inline std::string folderToRead(const std::string& legacyFolder) { return legacyFolder; }
inline std::string adoptFolder(const std::string& legacyFolder) { return legacyFolder; }
inline StatsCounterId counterId;  // what the ID file holds; legacy = missing
inline bool counterIdReadable = true;
inline bool readCounterId(const std::string&, StatsCounterId& id) {
  id = counterId;
  return counterIdReadable;
}
inline bool writeCounterId(const std::string&, const StatsCounterId& id) {
  counterId = id;
  counterIdReadable = true;
  return true;
}
}  // namespace StatsStorage
