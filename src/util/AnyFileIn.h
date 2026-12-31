#pragma once

#include <HalStorage.h>

// True when the folder holds at least one file: Storage.listFiles()'s view of it (no merge
// with the /.crosspoint twin), in one open instead of exists() plus a listing.
inline bool anyFileIn(const char* moduleName, const char* directory) {
  HalFile dir;
  if (!Storage.openFileForReadIfPresent(moduleName, directory, dir)) return false;
  bool found = false;
  if (dir.isDirectory()) {
    for (HalFile entry = dir.openNextFile(); entry && !found; entry = dir.openNextFile()) {
      found = !entry.isDirectory();
      entry.close();
    }
  }
  dir.close();
  return found;
}
