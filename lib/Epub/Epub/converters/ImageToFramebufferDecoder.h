#pragma once
#include <HalStorage.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

class GfxRenderer;

struct ImageDimensions {
  int16_t width;
  int16_t height;
};

struct RenderConfig {
  int x, y;
  int maxWidth, maxHeight;
  bool useGrayscale = true;
  bool useDithering = true;
  bool performanceMode = false;
  bool useExactDimensions = false;  // If true, use maxWidth/maxHeight as exact output size (no recalculation)
  std::string cachePath;            // If non-empty, decoder will write pixel cache to this path
  // If set, the decoder reads the image from this in-memory copy (PSRAM) instead of opening imagePath.
  const uint8_t* sourceData = nullptr;
  size_t sourceSize = 0;
  // Progressive JPEG: decode every scan (seconds) instead of only the first, 1/8 size one.
  bool allScans = false;
  // If set, only the output goes there, as maxWidth x maxHeight packed 2-bit levels (rows of
  // (maxWidth + 3) / 4 bytes): no framebuffer, no cache file. Needs useExactDimensions and x = y = 0.
  uint8_t* pixels = nullptr;
  // If set and turned true, the decode stops at its next output block and fails.
  const std::atomic<bool>* cancel = nullptr;
};

class ImageToFramebufferDecoder {
 public:
  virtual ~ImageToFramebufferDecoder() = default;

  virtual bool decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer, const RenderConfig& config) = 0;

  virtual bool getDimensions(const std::string& imagePath, ImageDimensions& dims) const = 0;

  virtual const char* getFormatName() const = 0;

  // Decode callbacks can run for seconds on large, valid source images. Yield
  // occasionally so the watchdog's idle task can run without changing limits.
  static void yieldDuringDecode(uint32_t& lastYieldMs);

 protected:
  // Size validation helpers
  static constexpr int MAX_SOURCE_WIDTH = 2048;
  // JPEGDEC streams scaled MCU blocks, so moderately wider JPEG sources are
  // safe as long as the total-pixel and heap guards still pass.
  static constexpr int MAX_JPEG_SOURCE_WIDTH = 4096;
  static constexpr int MAX_SOURCE_HEIGHT = 3072;
  static constexpr int64_t MAX_SOURCE_PIXELS = 2048LL * 3072LL;

  bool validateImageDimensions(int width, int height, const std::string& format, int maxSourceWidth = MAX_SOURCE_WIDTH);
  void warnUnsupportedFeature(const std::string& feature, const std::string& imagePath);
};
