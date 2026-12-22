#pragma once
#include <string>

#include "StatsCounterId.h"
// Identity: these suites test the folders' contents; test/stats_storage tests the per-reader paths.
namespace StatsStorage {
inline std::string folderToRead(const std::string& legacyFolder) { return legacyFolder; }
inline std::string adoptFolder(const std::string& legacyFolder) { return legacyFolder; }
inline bool readCounterId(const std::string&, StatsCounterId& id) {
  id = {};
  return true;
}
inline bool writeCounterId(const std::string&, const StatsCounterId&) { return true; }
}  // namespace StatsStorage
