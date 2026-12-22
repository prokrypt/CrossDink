#pragma once

#include <cstdint>

// Averaged downscaling needs the pixel cache: a later pass replays its exact
// levels instead of choosing a scaler again.
namespace PngToneMapperPolicy {
constexpr bool admits(const int srcWidth, const int srcHeight, const int dstWidth, const int dstHeight) {
  if (srcWidth <= 0 || srcHeight <= 0 || dstWidth <= 0 || dstHeight <= 0 || dstWidth > srcWidth ||
      dstHeight > srcHeight || (dstWidth == srcWidth && dstHeight == srcHeight)) {
    return false;
  }
  // The mapper counts the source pixels of one output pixel in 16 bits.
  const uint64_t cols = (static_cast<uint64_t>(srcWidth) + dstWidth - 1) / dstWidth;
  const uint64_t rows = (static_cast<uint64_t>(srcHeight) + dstHeight - 1) / dstHeight;
  return cols * rows <= UINT16_MAX;
}
}  // namespace PngToneMapperPolicy
