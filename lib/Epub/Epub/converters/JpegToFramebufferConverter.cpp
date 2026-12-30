#include "JpegToFramebufferConverter.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <JPEGDEC.h>
#include <Logging.h>
#include <Memory.h>
#include <MemoryBudget.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>

#include "DecodePipeline.h"
#include "DirectPixelWriter.h"
#include "DitherUtils.h"
#include "JpegSamplingBounds.h"
#include "PixelCache.h"
#include "lowzag/lowzag.h"

namespace {

// Context struct passed through JPEGDEC callbacks to avoid global mutable state.
// The draw callback receives this via pDraw->pUser (set by setUserPointer()).
// The file I/O callbacks receive the FsFile* via pFile->fHandle (set by jpegOpen()).
struct JpegContext {
  GfxRenderer* renderer{nullptr};
  const RenderConfig* config{nullptr};
  int screenWidth{0};
  int screenHeight{0};

  // Source dimensions after JPEGDEC's built-in scaling
  int scaledSrcWidth{0};
  int scaledSrcHeight{0};

  // Final output dimensions
  int dstWidth{0};
  int dstHeight{0};

  // Fine scale in 16.16 fixed-point (ESP32-C3 has no FPU).
  // X and Y axes use separate scale factors: the aspect ratio of the output (dstWidth/dstHeight)
  // may differ from the source (srcWidth/srcHeight) due to integer rounding of displayHeight.
  // Using a single (X-based) scale for both axes causes the wrong srcRow to be skipped
  // during nearest-neighbor downscaling, potentially losing critical image content.
  int32_t fineScaleFPX{1 << 16};  // X: src -> dst column mapping
  int32_t invScaleFPX{1 << 16};   // X: dst -> src column mapping
  int32_t fineScaleFPY{1 << 16};  // Y: src -> dst row mapping
  int32_t invScaleFPY{1 << 16};   // Y: dst -> src row mapping

  PixelCache cache;
  bool caching{false};
  uint32_t lastYieldMs{0};

  // Set when the decode runs on the worker core; blocks then reach
  // jpegDrawCallback() on this task through the pipeline.
  DecodePipeline* pipeline{nullptr};

  // JPEGDEC counts a decode that its draw callback stopped as a success, so
  // the stop (cancel, or a block that could not be drawn) is kept here. Set
  // from either core, read after the decode.
  std::atomic<bool> stopped{false};
};

int stopDecode(JpegContext* ctx) {
  if (ctx) ctx->stopped.store(true, std::memory_order_relaxed);
  return 0;
}

// JPEGDEC's 8-bit grayscale blocks come from its usUnalignedPixels buffer.
constexpr size_t JPEG_PIPELINE_SLOT_BYTES = (MAX_BUFFERED_PIXELS + 8) * sizeof(uint16_t);

// File I/O callbacks use pFile->fHandle to access the FsFile*,
// avoiding the need for global file state.
void* jpegOpen(const char* filename, int32_t* size) {
  auto f = makeUniqueNoThrow<FsFile>();
  if (!f) {
    LOG_ERR("JPG", "OOM: JPEG file handle (%" PRIu32 " free, %" PRIu32 " max alloc)", ESP.getFreeHeap(),
            ESP.getMaxAllocHeap());
    return nullptr;
  }
  if (!Storage.openFileForRead("JPG", std::string(filename), *f)) {
    return nullptr;
  }
  *size = f->size();
  return f.release();  // JPEGDEC owns this handle until jpegClose deletes it.
}

void jpegClose(void* handle) {
  FsFile* f = reinterpret_cast<FsFile*>(handle);
  if (f) {
    f->close();
    delete f;
  }
}

// JPEGDEC tracks file position via pFile->iPos internally (e.g. JPEGGetMoreData
// checks iPos < iSize to decide whether more data is available). The callbacks
// MUST maintain iPos to match the actual file position, otherwise progressive
// JPEGs with large headers fail during parsing.
int32_t jpegRead(JPEGFILE* pFile, uint8_t* pBuf, int32_t len) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  if (!f) return 0;
  int32_t bytesRead = f->read(pBuf, len);
  if (bytesRead < 0) return 0;
  pFile->iPos += bytesRead;
  return bytesRead;
}

int32_t jpegSeek(JPEGFILE* pFile, int32_t pos) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  if (!f) return -1;
  if (!f->seek(pos)) return -1;
  pFile->iPos = pos;
  return pos;
}

// The parser uses this conservative admission budget before extracting an
// image. Keep it in sync with the actual pinned JPEGDEC object below.
static_assert(sizeof(JPEGDEC) <= MemoryBudget::JPEG_DECODER_APPROX_BYTES, "JPEGDEC exceeded its shared memory budget");
static_assert(alignof(JPEGDEC) <= alignof(std::max_align_t), "JPEGDEC needs unsupported heap alignment");

bool initJpegDecoder(HeapObject<JPEGDEC>& decoder, const char* imagePath) {
  const MemoryPool preferredPool = MemoryBudget::jpegDecoderPool(sizeof(JPEGDEC));
  if (preferredPool == MemoryPool::None) {
    MemoryBudget::hasHeapForJpegDecoder("JPG", sizeof(JPEGDEC), imagePath);
    return false;
  }

  if (decoder.init(preferredPool)) {
    const auto internal = byteHeapSnapshot(MemoryPool::Internal);
    const auto psram = byteHeapSnapshot(MemoryPool::Psram);
    LOG_DBG("JPG", "JPEG decoder pool=%s bytes=%u; internal free=%u max=%u; psram free=%u max=%u",
            memoryPoolName(decoder.pool()), static_cast<unsigned>(sizeof(JPEGDEC)),
            static_cast<unsigned>(internal.free), static_cast<unsigned>(internal.largest),
            static_cast<unsigned>(psram.free), static_cast<unsigned>(psram.largest));
    return true;
  }

  if (preferredPool != MemoryPool::Psram) {
    const auto internal = byteHeapSnapshot(MemoryPool::Internal);
    const auto psram = byteHeapSnapshot(MemoryPool::Psram);
    LOG_ERR("JPG",
            "Failed to allocate JPEG decoder in internal heap (%u bytes; internal free=%u max=%u; psram free=%u "
            "max=%u)",
            static_cast<unsigned>(sizeof(JPEGDEC)), static_cast<unsigned>(internal.free),
            static_cast<unsigned>(internal.largest), static_cast<unsigned>(psram.free),
            static_cast<unsigned>(psram.largest));
    return false;
  }

  // A pool snapshot is only a preflight. If PSRAM changed before allocation,
  // take a fresh snapshot and use the established internal route only when it
  // remains safe; never weaken the C3 threshold as a fallback.
  const auto internal = byteHeapSnapshot(MemoryPool::Internal);
  const auto psram = byteHeapSnapshot(MemoryPool::Psram);
  LOG_ERR("JPG",
          "Failed to allocate JPEG decoder in PSRAM (%u bytes; internal free=%u max=%u; psram free=%u max=%u); "
          "checking internal fallback",
          static_cast<unsigned>(sizeof(JPEGDEC)), static_cast<unsigned>(internal.free),
          static_cast<unsigned>(internal.largest), static_cast<unsigned>(psram.free),
          static_cast<unsigned>(psram.largest));
  if (!MemoryBudget::canUseInternalHeapForJpegDecoder(internal)) {
    MemoryBudget::hasHeapForJpegDecoder("JPG", sizeof(JPEGDEC), imagePath);
    return false;
  }
  if (!decoder.init(MemoryPool::Internal)) {
    LOG_ERR("JPG", "Failed to allocate JPEG decoder in safe internal fallback (%u bytes)",
            static_cast<unsigned>(sizeof(JPEGDEC)));
    return false;
  }

  LOG_DBG("JPG", "JPEG decoder pool=internal fallback bytes=%u; internal free=%u max=%u; psram free=%u max=%u",
          static_cast<unsigned>(sizeof(JPEGDEC)), static_cast<unsigned>(byteHeapSnapshot(MemoryPool::Internal).free),
          static_cast<unsigned>(byteHeapSnapshot(MemoryPool::Internal).largest),
          static_cast<unsigned>(byteHeapSnapshot(MemoryPool::Psram).free),
          static_cast<unsigned>(byteHeapSnapshot(MemoryPool::Psram).largest));
  return true;
}

// Choose JPEGDEC's built-in scale factor for coarse downscaling.
// Returns the scale denominator (1, 2, 4, or 8) and sets jpegScaleOption.
int chooseJpegScale(float targetScale, int& jpegScaleOption) {
  if (targetScale <= 0.125f) {
    jpegScaleOption = JPEG_SCALE_EIGHTH;
    return 8;
  }
  if (targetScale <= 0.25f) {
    jpegScaleOption = JPEG_SCALE_QUARTER;
    return 4;
  }
  if (targetScale <= 0.5f) {
    jpegScaleOption = JPEG_SCALE_HALF;
    return 2;
  }
  jpegScaleOption = 0;
  return 1;
}

// Fixed-point 16.16 arithmetic avoids software float emulation on ESP32-C3 (no FPU).
constexpr int FP_SHIFT = 16;
constexpr int32_t FP_ONE = 1 << FP_SHIFT;
constexpr int32_t FP_MASK = FP_ONE - 1;

// Draws one 8-bit grayscale block at scaled-source position blockX/blockY.
// overlapLastRow: the last row only feeds interpolation; the next block draws it.
int drawGrayBlock(JpegContext* ctx, const int blockX, const int blockY, const int stride, const int validW,
                  const int blockH, const uint8_t* pixels, const bool overlapLastRow = false) {
  if (!ctx || !ctx->config || !ctx->renderer) return 0;
  if (ctx->config->cancel && ctx->config->cancel->load(std::memory_order_relaxed)) return 0;

  ImageToFramebufferDecoder::yieldDuringDecode(ctx->lastYieldMs);

  if (stride <= 0 || blockH <= 0 || validW <= 0) return 1;

  const bool useDithering = ctx->config->useDithering;
  bool caching = ctx->caching;
  const int32_t fineScaleFPX = ctx->fineScaleFPX;
  const int32_t invScaleFPX = ctx->invScaleFPX;
  const int32_t fineScaleFPY = ctx->fineScaleFPY;
  const int32_t invScaleFPY = ctx->invScaleFPY;
  GfxRenderer& renderer = *ctx->renderer;
  const int cfgX = ctx->config->x;
  const int cfgY = ctx->config->y;

  // Determine destination pixel range covered by this source block
  const int srcYEnd = blockY + blockH - (overlapLastRow ? 1 : 0);
  const int srcXEnd = blockX + validW;

  int dstYStart = (int)((int64_t)blockY * fineScaleFPY >> FP_SHIFT);
  int dstYEnd = (srcYEnd >= ctx->scaledSrcHeight) ? ctx->dstHeight : (int)((int64_t)srcYEnd * fineScaleFPY >> FP_SHIFT);
  int dstXStart = (int)((int64_t)blockX * fineScaleFPX >> FP_SHIFT);
  int dstXEnd = (srcXEnd >= ctx->scaledSrcWidth) ? ctx->dstWidth : (int)((int64_t)srcXEnd * fineScaleFPX >> FP_SHIFT);

  // Pre-clamp destination ranges to screen bounds (eliminates per-pixel screen checks)
  int clampYMax = ctx->dstHeight;
  if (ctx->screenHeight - cfgY < clampYMax) clampYMax = ctx->screenHeight - cfgY;
  if (dstYStart < -cfgY) dstYStart = -cfgY;
  if (dstYEnd > clampYMax) dstYEnd = clampYMax;

  int clampXMax = ctx->dstWidth;
  if (ctx->screenWidth - cfgX < clampXMax) clampXMax = ctx->screenWidth - cfgX;
  if (dstXStart < -cfgX) dstXStart = -cfgX;
  if (dstXEnd > clampXMax) dstXEnd = clampXMax;

  if (dstYStart >= dstYEnd || dstXStart >= dstXEnd) return 1;

  // Pre-compute orientation and render-mode state once per callback invocation
  DirectPixelWriter pw;
  pw.init(renderer);
  if (ctx->config->pixels) pw.clipRows = 0;  // writes nothing

  // The cache streams to disk one MCU-row band at a time. Flushing rows below
  // this block (raster order guarantees they are final) repositions the band;
  // cacheOriginY then maps screen rows to the band-local buffer rows. If a flush
  // write fails, stop caching for the rest of this decode (and let finalize drop
  // the partial file) rather than writing past the band buffer.
  DirectCacheWriter cw;
  int cacheOriginY = 0;
  if (caching) {
    if (!ctx->cache.advanceTo(dstYStart)) {
      caching = false;
      ctx->caching = false;
    } else {
      cw.init(ctx->cache.buffer, ctx->cache.bytesPerRow, ctx->cache.bandRows, ctx->cache.originX);
      cacheOriginY = ctx->config->y + ctx->cache.bandStart;
    }
  }

  // === 1:1 fast path: no scaling math ===
  if (fineScaleFPX == FP_ONE && fineScaleFPY == FP_ONE) {
    for (int dstY = dstYStart; dstY < dstYEnd; dstY++) {
      const int outY = cfgY + dstY;
      pw.beginRow(outY);
      if (caching) cw.beginRow(outY, cacheOriginY);
      const uint8_t* row = &pixels[(dstY - blockY) * stride];
      for (int dstX = dstXStart; dstX < dstXEnd; dstX++) {
        const int outX = cfgX + dstX;
        uint8_t gray = row[dstX - blockX];
        uint8_t dithered;
        if (useDithering) {
          dithered = applyBayerDither4Level(gray, outX, outY);
        } else {
          dithered = gray / 85;
          if (dithered > 3) dithered = 3;
        }
        pw.writePixel(outX, dithered);
        if (caching) cw.writePixel(outX, dithered);
      }
    }
    return 1;
  }

  // === Bilinear interpolation (upscale: fineScale > 1.0) ===
  // Smooths block boundaries that would otherwise create visible banding
  // on progressive JPEG DC-only decode (1/8 resolution upscaled to target).
  if (fineScaleFPX > FP_ONE || fineScaleFPY > FP_ONE) {
    const auto [safeXStart, safeXEnd] = jpegSampling::interiorRange(dstXStart, dstXEnd, blockX, validW, invScaleFPX);

    for (int dstY = dstYStart; dstY < dstYEnd; dstY++) {
      const int outY = cfgY + dstY;
      pw.beginRow(outY);
      if (caching) cw.beginRow(outY, cacheOriginY);
      const int32_t srcFyFP = dstY * invScaleFPY;
      const int32_t fy = srcFyFP & FP_MASK;
      const int32_t fyInv = FP_ONE - fy;
      int ly0 = (srcFyFP >> FP_SHIFT) - blockY;
      int ly1 = ly0 + 1;
      if (ly0 < 0) ly0 = 0;
      if (ly1 < 0) ly1 = 0;
      if (ly0 >= blockH) ly0 = blockH - 1;
      if (ly1 >= blockH) ly1 = blockH - 1;

      const uint8_t* row0 = &pixels[ly0 * stride];
      const uint8_t* row1 = &pixels[ly1 * stride];

      // Left edge (with X boundary clamping)
      for (int dstX = dstXStart; dstX < safeXStart; dstX++) {
        const int outX = cfgX + dstX;
        const int32_t srcFxFP = dstX * invScaleFPX;
        const int32_t fx = srcFxFP & FP_MASK;
        const int32_t fxInv = FP_ONE - fx;
        int lx0 = (srcFxFP >> FP_SHIFT) - blockX;
        int lx1 = lx0 + 1;
        if (lx0 < 0) lx0 = 0;
        if (lx1 < 0) lx1 = 0;
        if (lx0 >= validW) lx0 = validW - 1;
        if (lx1 >= validW) lx1 = validW - 1;

        int top = ((int)row0[lx0] * fxInv + (int)row0[lx1] * fx) >> FP_SHIFT;
        int bot = ((int)row1[lx0] * fxInv + (int)row1[lx1] * fx) >> FP_SHIFT;
        uint8_t gray = (uint8_t)((top * fyInv + bot * fy) >> FP_SHIFT);

        uint8_t dithered;
        if (useDithering) {
          dithered = applyBayerDither4Level(gray, outX, outY);
        } else {
          dithered = gray / 85;
          if (dithered > 3) dithered = 3;
        }
        pw.writePixel(outX, dithered);
        if (caching) cw.writePixel(outX, dithered);
      }

      // Interior (no X boundary checks — lx0 and lx0+1 guaranteed in bounds)
      for (int dstX = safeXStart; dstX < safeXEnd; dstX++) {
        const int outX = cfgX + dstX;
        const int32_t srcFxFP = dstX * invScaleFPX;
        const int32_t fx = srcFxFP & FP_MASK;
        const int32_t fxInv = FP_ONE - fx;
        const int lx0 = (srcFxFP >> FP_SHIFT) - blockX;

        int top = ((int)row0[lx0] * fxInv + (int)row0[lx0 + 1] * fx) >> FP_SHIFT;
        int bot = ((int)row1[lx0] * fxInv + (int)row1[lx0 + 1] * fx) >> FP_SHIFT;
        uint8_t gray = (uint8_t)((top * fyInv + bot * fy) >> FP_SHIFT);

        uint8_t dithered;
        if (useDithering) {
          dithered = applyBayerDither4Level(gray, outX, outY);
        } else {
          dithered = gray / 85;
          if (dithered > 3) dithered = 3;
        }
        pw.writePixel(outX, dithered);
        if (caching) cw.writePixel(outX, dithered);
      }

      // Right edge (with X boundary clamping)
      for (int dstX = safeXEnd; dstX < dstXEnd; dstX++) {
        const int outX = cfgX + dstX;
        const int32_t srcFxFP = dstX * invScaleFPX;
        const int32_t fx = srcFxFP & FP_MASK;
        const int32_t fxInv = FP_ONE - fx;
        int lx0 = (srcFxFP >> FP_SHIFT) - blockX;
        int lx1 = lx0 + 1;
        if (lx0 >= validW) lx0 = validW - 1;
        if (lx1 >= validW) lx1 = validW - 1;

        int top = ((int)row0[lx0] * fxInv + (int)row0[lx1] * fx) >> FP_SHIFT;
        int bot = ((int)row1[lx0] * fxInv + (int)row1[lx1] * fx) >> FP_SHIFT;
        uint8_t gray = (uint8_t)((top * fyInv + bot * fy) >> FP_SHIFT);

        uint8_t dithered;
        if (useDithering) {
          dithered = applyBayerDither4Level(gray, outX, outY);
        } else {
          dithered = gray / 85;
          if (dithered > 3) dithered = 3;
        }
        pw.writePixel(outX, dithered);
        if (caching) cw.writePixel(outX, dithered);
      }
    }
    return 1;
  }

  // === Nearest-neighbor (downscale: fineScale < 1.0) ===
  for (int dstY = dstYStart; dstY < dstYEnd; dstY++) {
    const int outY = cfgY + dstY;
    pw.beginRow(outY);
    if (caching) cw.beginRow(outY, cacheOriginY);
    const int32_t srcFyFP = dstY * invScaleFPY;
    int ly = (srcFyFP >> FP_SHIFT) - blockY;
    if (ly < 0) ly = 0;
    if (ly >= blockH) ly = blockH - 1;
    const uint8_t* row = &pixels[ly * stride];

    for (int dstX = dstXStart; dstX < dstXEnd; dstX++) {
      const int outX = cfgX + dstX;
      const int32_t srcFxFP = dstX * invScaleFPX;
      int lx = (srcFxFP >> FP_SHIFT) - blockX;
      if (lx < 0) lx = 0;
      if (lx >= validW) lx = validW - 1;
      uint8_t gray = row[lx];

      uint8_t dithered;
      if (useDithering) {
        dithered = applyBayerDither4Level(gray, outX, outY);
      } else {
        dithered = gray / 85;
        if (dithered > 3) dithered = 3;
      }
      pw.writePixel(outX, dithered);
      if (caching) cw.writePixel(outX, dithered);
    }
  }

  return 1;
}

int jpegDrawCallback(JPEGDRAW* pDraw) {
  // In EIGHT_BIT_GRAYSCALE mode, pPixels contains 8-bit grayscale values
  // Buffer is densely packed: stride = pDraw->iWidth, valid columns = pDraw->iWidthUsed
  auto* ctx = static_cast<JpegContext*>(pDraw->pUser);
  return drawGrayBlock(ctx, pDraw->x, pDraw->y, pDraw->iWidth, pDraw->iWidthUsed, pDraw->iHeight,
                       reinterpret_cast<const uint8_t*>(pDraw->pPixels))
             ? 1
             : stopDecode(ctx);
}

// Registered with JPEGDEC. Worker core in a split decode: copy the block out
// for the caller; otherwise draw it here.
int jpegDecoderCallback(JPEGDRAW* pDraw) {
  auto* ctx = reinterpret_cast<JpegContext*>(pDraw->pUser);
  if (!ctx || !ctx->pipeline) return jpegDrawCallback(pDraw);
  const size_t bytes = static_cast<size_t>(pDraw->iWidth) * static_cast<size_t>(pDraw->iHeight);
  if (pDraw->iWidth <= 0 || pDraw->iHeight <= 0 || bytes > ctx->pipeline->slotBytes()) {
    LOG_ERR("JPG", "Decoded block %dx%d does not fit the pipeline slot", pDraw->iWidth, pDraw->iHeight);
    return stopDecode(ctx);
  }
  uint8_t* slot = ctx->pipeline->acquire();
  if (!slot) return stopDecode(ctx);
  memcpy(slot, pDraw->pPixels, bytes);
  DecodePipeline::Block block;
  block.x = pDraw->x;
  block.y = pDraw->y;
  block.width = pDraw->iWidth;
  block.widthUsed = pDraw->iWidthUsed;
  block.height = pDraw->iHeight;
  ctx->pipeline->commit(block);
  return 1;
}

bool drawPipelinedJpegBlock(void* context, const DecodePipeline::Block& block) {
  JPEGDRAW draw{};
  draw.x = block.x;
  draw.y = block.y;
  draw.iWidth = block.width;
  draw.iWidthUsed = block.widthUsed;
  draw.iHeight = block.height;
  draw.iBpp = 8;
  draw.pPixels = reinterpret_cast<uint16_t*>(const_cast<uint8_t*>(block.pixels));
  draw.pUser = context;
  return jpegDrawCallback(&draw) != 0;
}

struct JpegDecodeJob {
  JPEGDEC* jpeg;
  int scaleOption;
};

int runJpegDecode(void* context) {
  auto* job = static_cast<JpegDecodeJob*>(context);
  return job->jpeg->decode(0, 0, job->scaleOption);
}

// A whole progressive JPEG in PSRAM, so a damaged one never leaves half a
// picture in the frame or the pixel cache.
struct ProgressiveImage {
  const RenderConfig& config;
  HeapByteBuffer pixels{};  // 8-bit gray, width * height
  FsFile file{};
  size_t inputOffset = 0;
  uint32_t lastYieldMs = millis();
  int width = 0;
  int height = 0;
  int rowsWritten = 0;
};

int readProgressive(void* user, uint8_t* buffer, const size_t size) {
  auto& image = *static_cast<ProgressiveImage*>(user);
  if (!image.config.sourceData) return image.file.read(buffer, size);
  const size_t length = std::min(size, image.config.sourceSize - image.inputOffset);
  memcpy(buffer, image.config.sourceData + image.inputOffset, length);
  image.inputOffset += length;
  return static_cast<int>(length);
}

void writeProgressiveRow(void* user, const int y, const int width, const uint8_t* rgb) {
  auto& image = *static_cast<ProgressiveImage*>(user);
  if (width != image.width || y != image.rowsWritten || y >= image.height) return;
  ++image.rowsWritten;
  uint8_t* row = image.pixels.get() + static_cast<size_t>(y) * width;
  for (int x = 0; x < width; ++x, rgb += 3) {
    row[x] = static_cast<uint8_t>((77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2]) >> 8);
  }
}

// Every scan of the file, at the smallest scale that still covers the drawn
// size and fits in PSRAM. False (nothing drawn) when none does, the file is
// damaged or the job was cancelled.
bool decodeProgressive(const std::string& path, ProgressiveImage& image, const int srcWidth, const int srcHeight,
                       const int dstWidth, const int dstHeight) {
  constexpr size_t MAX_MEMORY = 4 * 1024 * 1024;
  constexpr size_t PSRAM_RESERVE = 1024 * 1024;
  const auto pool = byteHeapSnapshot(MemoryPool::Psram);
  if (pool.free <= PSRAM_RESERVE) return false;
  const size_t budget = std::min(MAX_MEMORY, pool.free - PSRAM_RESERVE);
  const bool fromFile = !image.config.sourceData;
  if (fromFile && !Storage.openFileForRead("JPG", path, image.file)) return false;

  lowzag_cfg_t options{};
  options.struct_size = sizeof(options);
  options.target_w = std::min(srcWidth, dstWidth);
  options.target_h = std::min(srcHeight, dstHeight);
  options.mem_limit = budget;
  options.read = readProgressive;
  options.read_ctx = &image;
  options.row = writeProgressiveRow;
  options.row_ctx = &image;
  options.alloc = [](void*, size_t size) -> void* {
    return makeAlignedByteBufferNoThrow(size, MemoryPool::Psram).release();  // lowzag frees it below
  };
  options.free = [](void*, void* ptr) { HeapByteBuffer owner(static_cast<uint8_t*>(ptr)); };
  // Polled once per row of blocks.
  options.cancel = [](void* user) {
    auto& self = *static_cast<ProgressiveImage*>(user);
    ImageToFramebufferDecoder::yieldDuringDecode(self.lastYieldMs);
    return self.config.cancel && self.config.cancel->load(std::memory_order_relaxed) ? 1 : 0;
  };
  options.cancel_ctx = &image;

  // The frame header is normally near the beginning. Larger metadata ahead of
  // it keeps the DC-only decode.
  constexpr size_t MAX_HEADER_BYTES = 64 * 1024;
  HeapByteBuffer header;
  const uint8_t* headerData = image.config.sourceData;
  size_t headerSize = image.config.sourceSize;
  if (fromFile) {
    header = makeAlignedByteBufferNoThrow(MAX_HEADER_BYTES, MemoryPool::Psram);
    const int bytesRead = header ? image.file.read(header.get(), MAX_HEADER_BYTES) : 0;
    if (bytesRead <= 0) return false;
    headerSize = static_cast<size_t>(bytesRead);
    headerData = header.get();
  }

  int firstScale = 1;
  for (const int scale : {2, 4}) {
    if ((srcWidth + scale - 1) / scale >= options.target_w && (srcHeight + scale - 1) / scale >= options.target_h) {
      firstScale = scale;
    }
  }
  lowzag_estimate_t estimate{};
  estimate.struct_size = sizeof(estimate);
  for (int scale = firstScale; scale <= 4 && !image.pixels; scale *= 2) {
    options.force_scale = scale;
    const auto status = lowzag_estimate(&options, headerData, headerSize, &estimate);
    if (status == LOWZAG_ERR_NOMEM) continue;
    if (status != LOWZAG_OK) return false;
    const size_t pixels = static_cast<size_t>(estimate.out_w) * estimate.out_h;
    if (estimate.scale != scale || estimate.total_bytes > budget || pixels > budget - estimate.total_bytes) continue;
    image.pixels = makeAlignedByteBufferNoThrow(pixels, MemoryPool::Psram);
    image.width = estimate.out_w;
    image.height = estimate.out_h;
    // lowzag's limit leaves out its working state.
    options.mem_limit = budget - pixels - estimate.working_bytes;
  }
  header.reset();
  if (!image.pixels) return false;

  if (fromFile && !image.file.seek(0)) return false;
  lowzag_info_t info{};
  info.struct_size = sizeof(info);
  const auto status = lowzag_decode(&options, &info);
  if (status != LOWZAG_OK || image.rowsWritten != image.height) {
    LOG_ERR("JPG", "Progressive decode stopped at row %d of %d (status %d)", image.rowsWritten, image.height,
            static_cast<int>(status));
    return false;
  }
  LOG_INF("JPG", "Progressive JPEG decoded at %dx%d (1/%d, %u bytes peak)", image.width, image.height, info.scale,
          static_cast<unsigned>(estimate.total_bytes + static_cast<size_t>(image.width) * image.height));
  return true;
}

}  // namespace

bool JpegToFramebufferConverter::getDimensionsStatic(const std::string& imagePath, ImageDimensions& out) {
  HeapObject<JPEGDEC> jpeg;
  if (!initJpegDecoder(jpeg, imagePath.c_str())) {
    LOG_ERR("JPG", "Failed to allocate JPEG decoder for dimensions");
    return false;
  }

  // JPEGDEC does not close a file when JPEGInit rejects a malformed header,
  // and close() is not idempotent. Keep exactly one close after every attempt.
  const auto closeJpeg = ScopedCleanup{[&jpeg] { jpeg->close(); }};
  int rc = jpeg->open(imagePath.c_str(), jpegOpen, jpegClose, jpegRead, jpegSeek, nullptr);
  if (rc != 1) {
    LOG_ERR("JPG", "Failed to open JPEG for dimensions (err=%d): %s", jpeg->getLastError(), imagePath.c_str());
    return false;
  }

  out.width = jpeg->getWidth();
  out.height = jpeg->getHeight();

  return true;
}

bool JpegToFramebufferConverter::decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer,
                                                     const RenderConfig& config) {
  HeapObject<JPEGDEC> jpeg;
  if (!initJpegDecoder(jpeg, imagePath.c_str())) {
    LOG_ERR("JPG", "Failed to allocate JPEG decoder");
    return false;
  }

  JpegContext ctx;
  ctx.renderer = &renderer;
  ctx.config = &config;
  ctx.screenWidth = config.pixels ? config.maxWidth : renderer.getScreenWidth();
  ctx.screenHeight = config.pixels ? config.maxHeight : renderer.getScreenHeight();

  // Keep exactly one close after every attempted open, including malformed
  // JPEGs where JPEGDEC returns from JPEGInit without closing its file handle.
  bool jpegOpenAttempted = false;
  const auto closeJpeg = ScopedCleanup{[&] {
    if (jpegOpenAttempted) jpeg->close();
  }};
  const auto openJpeg = [&] {
    jpegOpenAttempted = true;
    // JPEGDEC only reads the buffer; its API is not const.
    return config.sourceData
               ? jpeg->openRAM(const_cast<uint8_t*>(config.sourceData), static_cast<int>(config.sourceSize),
                               jpegDecoderCallback)
               : jpeg->open(imagePath.c_str(), jpegOpen, jpegClose, jpegRead, jpegSeek, jpegDecoderCallback);
  };
  int rc = openJpeg();
  if (rc != 1) {
    LOG_ERR("JPG", "Failed to open JPEG (err=%d): %s", jpeg->getLastError(), imagePath.c_str());
    return false;
  }

  int srcWidth = jpeg->getWidth();
  int srcHeight = jpeg->getHeight();

  if (srcWidth <= 0 || srcHeight <= 0) {
    LOG_ERR("JPG", "Invalid JPEG dimensions: %dx%d", srcWidth, srcHeight);
    return false;
  }

  const bool isProgressive = jpeg->getJPEGType() == JPEG_MODE_PROGRESSIVE;

  // Calculate overall target scale
  float targetScale;
  int destWidth, destHeight;

  if (config.useExactDimensions && config.maxWidth > 0 && config.maxHeight > 0) {
    destWidth = config.maxWidth;
    destHeight = config.maxHeight;
    targetScale = (float)destWidth / srcWidth;
  } else {
    float scaleX = (config.maxWidth > 0 && srcWidth > config.maxWidth) ? (float)config.maxWidth / srcWidth : 1.0f;
    float scaleY = (config.maxHeight > 0 && srcHeight > config.maxHeight) ? (float)config.maxHeight / srcHeight : 1.0f;
    targetScale = (scaleX < scaleY) ? scaleX : scaleY;
    if (targetScale > 1.0f) targetScale = 1.0f;

    destWidth = (int)(srcWidth * targetScale);
    destHeight = (int)(srcHeight * targetScale);
  }

  // At half scale or smaller, JPEGDEC streams at most 4096 decoded columns from an 8192-wide source.
  const int maxSourceWidth = targetScale <= 0.5f ? 2 * MAX_JPEG_SOURCE_WIDTH : MAX_JPEG_SOURCE_WIDTH;
  if (!validateImageDimensions(srcWidth, srcHeight, "JPEG", maxSourceWidth)) {
    return false;
  }

  // Choose JPEGDEC built-in scaling for coarse downscaling.
  // Progressive JPEGs: JPEGDEC forces JPEG_SCALE_EIGHTH internally (DC-only
  // decode produces 1/8 resolution). We must match this to avoid the if/else
  // priority chain in DecodeJPEG selecting a different scale.
  int jpegScaleOption;
  int jpegScaleDenom;
  if (isProgressive) {
    jpegScaleOption = JPEG_SCALE_EIGHTH;
    jpegScaleDenom = 8;
  } else {
    jpegScaleDenom = chooseJpegScale(targetScale, jpegScaleOption);
  }

  if (destWidth <= 0 || destHeight <= 0) {
    LOG_ERR("JPG", "Degenerate output dimensions %dx%d for %s, skipping render", destWidth, destHeight,
            imagePath.c_str());
    return false;
  }

  // JPEGDEC decodes only the DC coefficients of a progressive file (1/8 size).
  ProgressiveImage progressive{config};
  bool fullProgressive = false;
  if (isProgressive && config.allScans && psramHeapAvailable()) {
    jpeg->close();  // one reader per file
    jpegOpenAttempted = false;
    fullProgressive = decodeProgressive(imagePath, progressive, srcWidth, srcHeight, destWidth, destHeight);
    progressive.file.close();
    if (!fullProgressive) {
      progressive.pixels.reset();
      if (config.cancel && config.cancel->load(std::memory_order_relaxed)) return false;
      if (openJpeg() != 1) {
        LOG_ERR("JPG", "Failed to reopen JPEG (err=%d): %s", jpeg->getLastError(), imagePath.c_str());
        return false;
      }
    }
  }
  if (isProgressive && !fullProgressive) LOG_INF("JPG", "Progressive JPEG: DC coefficients only (lower quality)");

  ctx.scaledSrcWidth = fullProgressive ? progressive.width : (srcWidth + jpegScaleDenom - 1) / jpegScaleDenom;
  ctx.scaledSrcHeight = fullProgressive ? progressive.height : (srcHeight + jpegScaleDenom - 1) / jpegScaleDenom;
  ctx.dstWidth = destWidth;
  ctx.dstHeight = destHeight;
  if (ctx.scaledSrcWidth <= 0 || ctx.scaledSrcHeight <= 0) {
    LOG_ERR("JPG", "Invalid scaled JPEG dimensions: src=%dx%d scaled=%dx%d dst=%dx%d", srcWidth, srcHeight,
            ctx.scaledSrcWidth, ctx.scaledSrcHeight, destWidth, destHeight);
    return false;
  }

  ctx.fineScaleFPX = (int32_t)((int64_t)destWidth * FP_ONE / ctx.scaledSrcWidth);
  ctx.fineScaleFPY = (int32_t)((int64_t)destHeight * FP_ONE / ctx.scaledSrcHeight);
  ctx.invScaleFPX = (int32_t)((int64_t)ctx.scaledSrcWidth * FP_ONE / destWidth);
  ctx.invScaleFPY = (int32_t)((int64_t)ctx.scaledSrcHeight * FP_ONE / destHeight);

  if (!fullProgressive) {
    // Set pixel type to 8-bit grayscale (must be after open())
    jpeg->setPixelType(EIGHT_BIT_GRAYSCALE);
    jpeg->setUserPointer(&ctx);
  }

  // Start streaming the pixel cache to disk. The band only needs to hold the
  // tallest single decode block: a JPEGDEC MCU cell is at most 16 scaled-source
  // rows tall, which our fine scale maps to this many output rows.
  ctx.caching = config.pixels || !config.cachePath.empty();
  if (config.pixels) {
    ctx.cache.beginExternal(config.pixels, destWidth, destHeight);
  } else if (ctx.caching) {
    const int maxBlockDstRows = (int)(((int64_t)16 * ctx.fineScaleFPY) >> FP_SHIFT) + 2;
    if (!ctx.cache.begin(config.cachePath, destWidth, destHeight, config.x, config.y, maxBlockDstRows)) {
      LOG_ERR("JPG", "Failed to start cache stream, continuing without caching");
      ctx.caching = false;
    }
  }

  ctx.lastYieldMs = millis();
  const uint32_t decodeStarted = millis();
  // Decode (Huffman + IDCT) on the worker core while this task dithers the
  // previous blocks; the split falls back to an inline decode.
  DecodePipeline pipeline;
  JpegDecodeJob job{jpeg.get(), jpegScaleOption};
  bool decoded = false;
  if (fullProgressive) {
    constexpr int BAND_ROWS = 16;  // as the tallest JPEGDEC block, which sizes the cache band
    rc = 1;
    for (int y = 0; rc == 1 && y < progressive.height; y += BAND_ROWS) {
      const int end = std::min(y + BAND_ROWS, progressive.height);
      const bool overlap = end < progressive.height;
      rc = drawGrayBlock(&ctx, 0, y, progressive.width, progressive.width, end - y + (overlap ? 1 : 0),
                         progressive.pixels.get() + static_cast<size_t>(y) * progressive.width, overlap);
    }
    decoded = true;
  } else if (DecodePipeline::worthSplitting() && pipeline.begin(JPEG_PIPELINE_SLOT_BYTES)) {
    ctx.pipeline = &pipeline;
    decoded = pipeline.run(runJpegDecode, &job, drawPipelinedJpegBlock, &ctx, rc);
    ctx.pipeline = nullptr;
  }
  if (!decoded) rc = jpeg->decode(0, 0, jpegScaleOption);
  LOG_DBG("JPG", "Decoded %s: ok=%d time=%ums", imagePath.c_str(), rc == 1,
          static_cast<unsigned>(millis() - decodeStarted));

  if (rc != 1 || ctx.stopped.load(std::memory_order_relaxed)) {
    // A cancel is the caller's doing; the partial cache is dropped either way.
    if (config.cancel && config.cancel->load(std::memory_order_relaxed)) {
      LOG_DBG("JPG", "Decode cancelled: %s", imagePath.c_str());
    } else {
      LOG_ERR("JPG", "Decode failed (rc=%d, lastError=%d)", rc, jpeg->getLastError());
    }
    if (ctx.caching) ctx.cache.abort();
    return false;
  }

  // Finalize the streamed cache file. Note: a flush failure mid-decode clears
  // ctx.caching (the partial file is dropped), so re-read the flag here.
  if (ctx.caching) {
    // Unmarked after a failed full decode too: it would fail again.
    ctx.cache.finalize(/*coarse=*/isProgressive && !config.allScans);
  }

  return true;
}

bool JpegToFramebufferConverter::supportsFormat(const std::string& extension) {
  return FsHelpers::hasJpgExtension(extension);
}
