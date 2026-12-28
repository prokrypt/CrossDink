#pragma once
#include <HalStorage.h>
#include <Memory.h>

#include <atomic>
#include <memory>
#include <string>

#include "Block.h"

class ImageBlock final : public Block {
 public:
  ImageBlock(std::string imagePath, std::string sourcePath, int16_t width, int16_t height);
  ~ImageBlock() override = default;

  const std::string& getImagePath() const { return imagePath; }
  int16_t getWidth() const { return width; }
  int16_t getHeight() const { return height; }

  void prepareCache() const;
  bool hasValidCache() const;
  bool needsDecode() const;
  void renderPlaceholder(GfxRenderer& renderer, int x, int y, bool foregroundBlack) const;
  static void clearSessionRenderFailures();
  static bool hasSessionRenderFailures();
  static void releaseSessionPixelCache();

  // The section builder only reads image headers. The reader supplies this
  // allocation-free callback pair to seed a bundled pixel cache or extract the
  // original image on its first render.
  using ExtractFn = bool (*)(void* context, const char* sourcePath, const char* destinationPath);
  using SeedCacheFn = bool (*)(void* context, const char* sourcePath, int width, int height,
                               const char* destinationPath);
  // Inflates the source into a memory buffer (PSRAM) and sets size; empty when
  // memory is short, so the caller extracts to the SD card instead.
  using LoadFn = HeapByteBuffer (*)(void* context, const char* sourcePath, size_t& size);
  // With `load`, inline first views decode JPEG/PNG/GIF from memory instead of an SD copy.
  static void setExtractor(void* context, ExtractFn extract, SeedCacheFn seedCache, LoadFn load = nullptr);

  // First-view cache build off the render task. beginBackgroundCache() runs on
  // the render task first; buildCacheInBackground() then extracts the source
  // with the given callbacks and decodes it into `target` (an offscreen
  // renderer) only to write the pixel cache. With `load`, the source is decoded
  // from memory and never written to the SD card. It touches no session state, so a
  // failure is reported back for rememberFailure() on the render task. While it
  // runs, render() draws this image's placeholder.
  enum class CacheBuild : uint8_t { Built, Failed, Cancelled };
  void beginBackgroundCache(bool detail = false) const;
  CacheBuild buildCacheInBackground(GfxRenderer& target, int x, int y, void* context, ExtractFn extract,
                                    SeedCacheFn seedCache, LoadFn load, const std::atomic<bool>& cancel,
                                    bool detail = false) const;
  void rememberFailure() const;
  // The cache holds only the first scan of a progressive JPEG. A `detail` build
  // decodes all of them into a second file while render() keeps using the first;
  // adoptDetailCache() then swaps them, where no render can run.
  bool hasCoarseCache() const;
  void adoptDetailCache() const;

  BlockType getType() override { return IMAGE_BLOCK; }
  bool isEmpty() override { return false; }

  // Full-screen viewer. Decodes the source image at outWidth x outHeight into packedBytes() of 2-bit levels. A true
  // `cancel` stops it. Uses the reader's extractor, so only while that reader is open.
  static size_t packedBytes(int outWidth, int outHeight) { return static_cast<size_t>((outWidth + 3) / 4) * outHeight; }
  bool decodePixels(GfxRenderer& renderer, int outWidth, int outHeight, uint8_t* pixels,
                    const std::atomic<bool>& cancel) const;
  // Draws such pixels at (x, y), clipped to the screen, as render() draws a cached image.
  static void drawPixels(GfxRenderer& renderer, const uint8_t* pixels, int width, int height, int x, int y);

  void render(GfxRenderer& renderer, const int x, const int y, const bool foregroundBlack);
  bool serialize(FsFile& file);
  static std::unique_ptr<ImageBlock> deserialize(FsFile& file);

 private:
  std::string imagePath;
  std::string sourcePath;
  int16_t width;
  int16_t height;

  static void* extractContext;
  static ExtractFn extractFn;
  static SeedCacheFn seedCacheFn;
  static LoadFn loadFn;
};
