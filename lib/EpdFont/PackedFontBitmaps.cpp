#include "PackedFontBitmaps.h"

#include <Logging.h>

#include <atomic>
#include <mutex>

namespace {
// The render task, the preload worker and off-screen page draws can ask for the
// same face at once. Held for one face's inflate (3.5-6.3 ms) at most.
std::mutex loadMutex;
}  // namespace

const uint8_t* PackedFontData::load(const EpdFontData* font) {
  // Only the constructor sets bitmapLoader, on objects that are never const.
  auto& self = const_cast<PackedFontData&>(static_cast<const PackedFontData&>(*font));
  std::lock_guard<std::mutex> lock(loadMutex);
  if (self.bitmap || self.failed) return self.bitmap;
  // Size: packed.rawSize, 10-45 KB per UI font.
  self.storage = inflatePackedAsset(self.packed, "FONT", PackedAssetFallback::PsramThenDefault);
  if (!self.storage) {
    self.failed = true;
    LOG_ERR("FONT", "Cannot unpack font bitmaps (%u bytes); its text will draw blank", unsigned(self.packed.rawSize));
    return nullptr;
  }
  // Glyph draws read `bitmap` without the lock: the bytes must be there first.
  std::atomic_thread_fence(std::memory_order_release);
  self.bitmap = self.storage.get();
  return self.bitmap;
}
