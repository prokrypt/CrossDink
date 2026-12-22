#pragma once
#include <GrayscaleCapabilities.h>

#include <cstdint>
#include <cstring>
#include <vector>
class HalDisplay {
 public:
  static constexpr int DISPLAY_WIDTH = 792, DISPLAY_HEIGHT = 481, DISPLAY_WIDTH_BYTES = 99, BUFFER_SIZE = 99 * 481;
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  using GrayscaleMode = freeink::GrayscaleMode;
  using GrayscaleCapabilities = freeink::GrayscaleCapabilities;
  bool absoluteSupported = true;
  int canceled = 0;
  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode) const {
    GrayscaleCapabilities caps;
    if (absoluteSupported) caps.encoding = freeink::GrayscaleEncoding::AbsolutePlanes;
    return caps;
  }
  bool displayGrayscaleBase(GrayscaleMode, RefreshMode, bool) { return absoluteSupported; }
  int width, height, stride;
  mutable std::vector<uint8_t> bw;
  HalDisplay(int w = 792, int h = 481) : width(w), height(h), stride((w + 7) / 8), bw(stride * h, 0xA5) {}
  uint8_t* getFrameBuffer() const { return bw.data(); }
  int getDisplayWidth() const { return width; }
  int getDisplayHeight() const { return height; }
  int getDisplayWidthBytes() const { return stride; }
  uint32_t getBufferSize() const { return bw.size(); }
  void clearScreen(uint8_t c) const { memset(bw.data(), c, bw.size()); }
  bool isInverted() const { return false; }
  uint8_t* lendFrameBufferStorage(uint32_t* size) {
    *size = bw.size();
    return bw.data();
  }
  void returnFrameBufferStorage() {}
  void drawImage(const uint8_t*, int, int, int, int) {}
  void displayBuffer(RefreshMode, bool) {}
  void displayBufferAsync(RefreshMode) {}
  void waitRefreshComplete() {}
  void displayBufferDeferred(RefreshMode) {}
  bool isRefreshPending() const { return false; }
  bool isRefreshBusy() { return false; }
  bool supportsAsyncRefresh() const { return true; }
  bool supportsAsyncGrayscaleBase() const { return true; }
  void displayGrayscaleBase(RefreshMode, bool) {}
  bool displayGrayscaleBaseAsync(RefreshMode) { return false; }
  bool supportsDeferredGrayscaleBase() const { return false; }
  void preconditionGrayscale() {}
  void preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}
  void copyGrayscaleLsbBuffers(const uint8_t*) {}
  void copyGrayscaleMsbBuffers(const uint8_t*) {}
  void displayGrayBuffer(bool) {}
  bool displayGrayBufferAsync() { return false; }
  void writeGrayscalePlaneStrip(bool, const uint8_t*, uint16_t, uint16_t) {}
  bool shouldSkipImageBlanking() const { return false; }
  void setSmoothGray(bool) {}
  void setInvertedTextGray(bool) {}
  bool supportsInvertedImageGray() const { return false; }
  void setInvertedImageGray(bool) {}
  bool fastTracksPanel() const { return false; }
  bool supportsStripGrayscale() const { return true; }
  void cleanupGrayscaleBuffers(const uint8_t* buffer) {
    if (!buffer) ++canceled;
  }
};
