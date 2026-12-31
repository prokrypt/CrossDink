#pragma once

#include <Memory.h>
#include <PackedAsset.h>

#include "EpdFontData.h"

// A built-in font generated with `fontconvert.py --pack-bitmaps`: its
// EpdFontData has no bitmaps, only one raw-DEFLATE blob in flash. This copy
// inflates the blob (PSRAM first, then the default heap: the UI cannot draw
// text without it) when the first glyph is drawn, or in preload(). Measuring
// text never needs it. Construct it before the EpdFont that points at it; it
// must live as long as that font. If the blob cannot be unpacked, the font's
// glyphs draw blank.
class PackedFontData : public EpdFontData {
 public:
  PackedFontData(const EpdFontData& font, const PackedAsset& bitmaps) : EpdFontData(font), packed(bitmaps) {
    bitmapLoader = load;
  }
  PackedFontData(const PackedFontData&) = delete;
  PackedFontData& operator=(const PackedFontData&) = delete;

  void preload() const { load(this); }

 private:
  static const uint8_t* load(const EpdFontData* font);

  PackedAsset packed;
  HeapByteBuffer storage;
  bool failed = false;  // one try, one log line; not one per glyph
};
