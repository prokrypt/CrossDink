#pragma once
#include <HalStorage.h>

#include <cstddef>
#include <cstdint>

// Writes through to the Storage stub.
namespace HeldWrites {
inline bool saveFile(const char* path, const uint8_t* data, const size_t len, bool) {
  HalFile file;
  return Storage.openFileForWrite("TEST", path, file) && file.write(data, len) == len;
}
inline int heldFile(const char*, uint8_t*, size_t) { return -1; }
}  // namespace HeldWrites
