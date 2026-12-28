#pragma once

#include <BitmapHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <stdint.h>

#include <algorithm>

// Direct framebuffer writer that eliminates per-pixel overhead from the image
// rendering hot path.  Pre-computes orientation transform as linear coefficients
// and caches render-mode state so the inner loop is: one multiply, one add,
// one shift, and one AND per pixel — no branches, no method calls.
//
// Caller is responsible for ensuring (outX, outY) are within screen bounds.
// ImageBlock::render() already validates this before entering the pixel loop,
// and the JPEG/PNG callbacks pre-clamp destination ranges to screen bounds.
struct DirectPixelWriter {
  // Reader Images "Display: BW dark / BW / Dither": images skip the gray
  // planes. In the BW pass BW dark blackens every non-white level (the default
  // BW mapping), BW only the two dark levels, and Dither error-diffuses cached
  // images (ImageBlock), which writes only levels 0/3 here. Set by the reader
  // for the duration of a page render only.
  enum BwImages : uint8_t { BW_IMAGES_OFF, BW_IMAGES_DARK, BW_IMAGES_BW, BW_IMAGES_DITHER };
  static inline uint8_t bwImages = BW_IMAGES_OFF;
  // Image viewer decode-once: while set, writePixel ignores the render mode and
  // stores each pixel's level (after the bwImages mapping) as two full-frame
  // physical bit planes, bit 0 in [0] and bit 1 in [1] (1 = white). These are
  // the Direct gray planes, and their AND is the B/W image.
  static inline uint8_t* levelPlanes[2] = {nullptr, nullptr};

  uint8_t* fb;
  GfxRenderer::RenderMode mode;
  bool absoluteGray;  // complete gray planes (image viewer) rather than overlay masks
  uint8_t* levelLsb;  // levelPlanes at init()
  uint8_t* levelMsb;
  uint8_t* pairMsb;            // MSB overlay plane drawn along with the LSB one in fb, or null
  uint16_t displayWidthBytes;  // Runtime framebuffer stride (X4: 100, X3: 99)
  // Active write target: for tiled grayscale, fb is the band scratch, originY is
  // the band's top physical row, and clipRows is the band height. Off-band
  // pixels are dropped. With no strip active these collapse to the full frame
  // (originY 0, clipRows panelHeight) so the clip doubles as a bounds guard.
  int originY;
  int clipRows;

  // Orientation is collapsed into a linear transform:
  //   phyX = phyXBase + x * phyXStepX + y * phyXStepY
  //   phyY = phyYBase + x * phyYStepX + y * phyYStepY
  int phyXBase, phyYBase;
  int phyXStepX, phyYStepX;  // per logical-X step
  int phyXStepY, phyYStepY;  // per logical-Y step

  // Row-precomputed: the Y-dependent portion of the physical coords
  int rowPhyXBase, rowPhyYBase;

  void init(GfxRenderer& renderer) {  // cppcheck-suppress constParameterReference ; getWriteTarget() is non-const
    fb = renderer.getWriteTarget();
    originY = renderer.getWriteOriginY();
    clipRows = renderer.getWriteRows();
    mode = renderer.getRenderMode();
    absoluteGray = renderer.grayPlanesAreAbsolute();
    levelLsb = levelPlanes[0];
    levelMsb = levelPlanes[1];
    pairMsb = renderer.getGrayPairMsb();
    displayWidthBytes = renderer.getDisplayWidthBytes();

    const int phyW = renderer.getDisplayWidth();
    const int phyH = renderer.getDisplayHeight();

    switch (renderer.getOrientation()) {
      case GfxRenderer::Portrait:
        // phyX = y, phyY = (phyH-1) - x
        phyXBase = 0;
        phyYBase = phyH - 1;
        phyXStepX = 0;
        phyYStepX = -1;
        phyXStepY = 1;
        phyYStepY = 0;
        break;
      case GfxRenderer::LandscapeClockwise:
        // phyX = (phyW-1) - x, phyY = (phyH-1) - y
        phyXBase = phyW - 1;
        phyYBase = phyH - 1;
        phyXStepX = -1;
        phyYStepX = 0;
        phyXStepY = 0;
        phyYStepY = -1;
        break;
      case GfxRenderer::PortraitInverted:
        // phyX = (phyW-1) - y, phyY = x
        phyXBase = phyW - 1;
        phyYBase = 0;
        phyXStepX = 0;
        phyYStepX = 1;
        phyXStepY = -1;
        phyYStepY = 0;
        break;
      case GfxRenderer::LandscapeCounterClockwise:
        // phyX = x, phyY = y
        phyXBase = 0;
        phyYBase = 0;
        phyXStepX = 1;
        phyYStepX = 0;
        phyXStepY = 0;
        phyYStepY = 1;
        break;
      default:
        // Fallback to LandscapeCounterClockwise (identity transform)
        phyXBase = 0;
        phyYBase = 0;
        phyXStepX = 1;
        phyYStepX = 0;
        phyXStepY = 0;
        phyYStepY = 1;
        break;
    }
  }

  // Call once per row before the column loop.
  // Pre-computes the Y-dependent portion so writePixel() only needs the X part.
  inline void beginRow(int logicalY) {
    rowPhyXBase = phyXBase + logicalY * phyXStepY;
    rowPhyYBase = phyYBase + logicalY * phyYStepY;
  }

  // Write a single 2-bit dithered pixel value to the framebuffer.
  // Must be called after beginRow() for the current row.
  // No bounds checking — caller guarantees coordinates are valid.
  inline void writePixel(int logicalX, uint8_t pixelValue) const {
    if (levelLsb) {
      if (bwImages) pixelValue = pixelValue < (bwImages == BW_IMAGES_BW ? 2 : 3) ? 0 : 3;
      writeLevel(logicalX, pixelValue);
      return;
    }
    // Determine whether to draw based on render mode
    bool draw;
    bool state;
    switch (mode) {
      case GfxRenderer::BW:
        draw = pixelValue < (bwImages == BW_IMAGES_BW ? 2 : 3);
        state = true;
        break;
      case GfxRenderer::GRAYSCALE_MSB:
      case GfxRenderer::GRAYSCALE_LSB: {
        const auto pixel = grayPlanePixel(pixelValue, pairMsb || mode == GfxRenderer::GRAYSCALE_MSB, absoluteGray);
        draw = pixel.write;
        state = pixel.black;
        break;
      }
      default:
        return;
    }

    if (!draw) return;

    const int phyX = rowPhyXBase + logicalX * phyXStepX;
    const int phyY = rowPhyYBase + logicalX * phyYStepX;

    // Band-local row. The unsigned compare drops both off-band pixels (strip
    // mode) and any out-of-frame row (full-frame mode) in one branch.
    const int sy = phyY - originY;
    if (static_cast<unsigned>(sy) >= static_cast<unsigned>(clipRows)) return;

    const uint16_t byteIndex = static_cast<uint16_t>(sy * displayWidthBytes + (phyX >> 3));
    const uint8_t bitMask = 1 << (7 - (phyX & 7));

    if (pairMsb) {
      pairMsb[byteIndex] |= bitMask;
      if (pixelValue != 1) return;  // light gray is in the MSB plane only
    }
    if (state) {
      fb[byteIndex] &= ~bitMask;  // Clear bit (draw black)
    } else {
      fb[byteIndex] |= bitMask;  // Set bit (draw white)
    }
  }

  // Draws packed rows (2-bit levels, 4 per byte, MSB first) with the same rules
  // as writePixel(): columns [x0, x1) of `rowCount` rows, where column 0 is at
  // logicalX0 and the first row at logicalY. Portrait only: eight rows there
  // share one framebuffer byte per column, so it is written once instead of
  // eight times. Returns false, drawing nothing, when writePixel() must be used.
  bool writePackedRows(const uint8_t* rows, const int bytesPerRow, const int rowCount, const int x0, const int x1,
                       const int logicalX0, const int logicalY) const {
    if (phyXStepX != 0 || levelLsb ||
        (mode != GfxRenderer::BW && mode != GfxRenderer::GRAYSCALE_LSB && mode != GfxRenderer::GRAYSCALE_MSB))
      return false;
    constexpr uint32_t PIXELS = 0x55555555;  // one bit per 2-bit pixel
    const bool bw = mode == GfxRenderer::BW;
    const bool replace = !bw && absoluteGray;  // absolute gray planes also write black
    for (int row = 0; row < rowCount;) {
      const int phyX = phyXBase + (logicalY + row) * phyXStepY;
      const int firstBit = 7 - (phyX & 7);
      const int count = std::min(rowCount - row, phyXStepY > 0 ? firstBit + 1 : 8 - firstBit);
      uint8_t written = 0;
      for (int i = 0; i < count; ++i) written |= 1u << (firstBit - i * phyXStepY);

      for (int x = x0; x < x1;) {
        // Four pixels of up to eight rows; the byte of the row drawn at bit b
        // goes to byte b of tile[1]:tile[0].
        uint32_t tile[2] = {0, 0};
        uint32_t msbTile[2] = {0, 0};  // the same for pairMsb
        const uint8_t* source = rows + static_cast<size_t>(row) * bytesPerRow + (x >> 2);
        for (int i = 0; i < count; ++i, source += bytesPerRow) {
          const int bit = firstBit - i * phyXStepY;
          tile[bit >> 2] |= static_cast<uint32_t>(*source) << ((bit & 3) * 8);
        }
        for (int i = 0; i < 2; ++i) {
          uint32_t& levels = tile[i];
          const uint32_t low = levels & PIXELS;
          const uint32_t high = (levels >> 1) & PIXELS;
          if (pairMsb) msbTile[i] = low ^ high;
          if (bw)
            levels = (bwImages == BW_IMAGES_BW ? high : low & high) ^ PIXELS;  // black pixels
          else if (absoluteGray)
            levels = mode == GfxRenderer::GRAYSCALE_MSB ? high : low;  // white pixels
          else
            levels = mode == GfxRenderer::GRAYSCALE_MSB ? low ^ high : low & ~high;  // overlay pixels
        }
        const int end = std::min(x1, (x | 3) + 1);
        for (; x < end; ++x) {
          const int shift = 6 - (x & 3) * 2;
          // Gathers bits 0, 8, 16 and 24 of each word into one nibble.
          const auto nibble = [shift](const uint32_t word) {
            return (((word >> shift) & 0x01010101U) * 0x10204080U) >> 28;
          };
          const uint8_t bits = static_cast<uint8_t>(nibble(tile[1]) << 4 | nibble(tile[0])) & written;
          const uint8_t msbBits =
              pairMsb ? static_cast<uint8_t>(nibble(msbTile[1]) << 4 | nibble(msbTile[0])) & written : 0;
          if (!replace && !bits && !msbBits) continue;
          const int sy = phyYBase + (logicalX0 + x) * phyYStepX - originY;
          if (static_cast<unsigned>(sy) >= static_cast<unsigned>(clipRows)) continue;
          const int offset = sy * displayWidthBytes + (phyX >> 3);
          if (pairMsb) pairMsb[offset] |= msbBits;
          uint8_t& target = fb[offset];
          if (bw)
            target &= ~bits;
          else
            target = (replace ? target & ~written : target) | bits;
        }
      }
      row += count;
    }
    return true;
  }

 private:
  inline void writeLevel(const int logicalX, const uint8_t level) const {
    const int phyX = rowPhyXBase + logicalX * phyXStepX;
    const int phyY = rowPhyYBase + logicalX * phyYStepX;
    const int sy = phyY - originY;
    if (static_cast<unsigned>(sy) >= static_cast<unsigned>(clipRows)) return;
    const uint16_t byteIndex = static_cast<uint16_t>(sy * displayWidthBytes + (phyX >> 3));
    const uint8_t bitMask = 1 << (7 - (phyX & 7));
    if (level & 1)
      levelLsb[byteIndex] |= bitMask;
    else
      levelLsb[byteIndex] &= ~bitMask;
    if (level & 2)
      levelMsb[byteIndex] |= bitMask;
    else
      levelMsb[byteIndex] &= ~bitMask;
  }
};

// Direct cache writer that eliminates per-pixel overhead from PixelCache::setPixel().
// Pre-computes row pointer so the inner loop is just byte index + bit manipulation.
//
// The cache buffer is a small streaming band (e.g. 16 rows), not the full image,
// so a band-relative row/column that lands outside it would corrupt adjacent
// heap. This writer therefore bounds-checks every access: beginRow() invalidates
// the row when it falls outside the band, and writePixel() drops out-of-range
// columns. This path only runs during the single decode that populates the
// cache, never on the screen render hot path, so the checks are cheap.
struct DirectCacheWriter {
  uint8_t* buffer;
  int bytesPerRow;
  int bandRows;
  int originX;
  uint8_t* rowPtr;  // Pre-computed for current row; nullptr if row is out of band

  void init(uint8_t* cacheBuffer, int cacheBytesPerRow, int cacheBandRows, int cacheOriginX) {
    buffer = cacheBuffer;
    bytesPerRow = cacheBytesPerRow;
    bandRows = cacheBandRows;
    originX = cacheOriginX;
    rowPtr = nullptr;
  }

  // Call once per row before the column loop. Drops rows outside the band.
  inline void beginRow(int screenY, int cacheOriginY) {
    const int localRow = screenY - cacheOriginY;
    rowPtr = (static_cast<unsigned>(localRow) < static_cast<unsigned>(bandRows))
                 ? buffer + (size_t)localRow * bytesPerRow
                 : nullptr;
  }

  // Write a 2-bit pixel value. Drops the write if the row is out of band or the
  // column is out of range.
  inline void writePixel(int screenX, uint8_t value) const {
    if (!rowPtr) return;
    const int localX = screenX - originX;
    const int byteIdx = localX >> 2;  // localX / 4
    if (static_cast<unsigned>(byteIdx) >= static_cast<unsigned>(bytesPerRow)) return;
    const int bitShift = 6 - (localX & 3) * 2;  // MSB first: pixel 0 at bits 6-7
    rowPtr[byteIdx] = (rowPtr[byteIdx] & ~(0x03 << bitShift)) | ((value & 0x03) << bitShift);
  }
};
