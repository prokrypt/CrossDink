#include "ImageFrame.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "Epub/converters/DirectPixelWriter.h"

uint8_t readerImageLook() {
  switch (SETTINGS.imageRendering) {
    case CrossPointSettings::IMAGES_DISPLAY_BW_DARK:
      return DirectPixelWriter::BW_IMAGES_DARK;
    case CrossPointSettings::IMAGES_DISPLAY_BW:
      return DirectPixelWriter::BW_IMAGES_BW;
    case CrossPointSettings::IMAGES_DISPLAY_DITHER:
      return DirectPixelWriter::BW_IMAGES_DITHER;
    default:
      return DirectPixelWriter::BW_IMAGES_OFF;
  }
}

bool showImageFrame(GfxRenderer& renderer, const bool gray, const std::atomic<bool>& cancel,
                    const std::function<bool()>& drawFrame) {
  // PSRAM boards with Direct gray (X4 Pro) show the image once, as the sleep screen does: both
  // gray planes render into PSRAM, then one direct-gray refresh, instead of a B/W image on a
  // full refresh followed by the gray pass. Nothing reaches the panel until the planes are
  // done, so input can drop the draw between decodes with no panel state to undo.
  HeapByteBuffer lsbPlane;
  HeapByteBuffer msbPlane;
  if (gray && renderer.supportsDirectGrayscale() && psramHeapAvailable()) {
    const size_t planeBytes = static_cast<size_t>(renderer.getDisplayWidthBytes()) * renderer.getDisplayHeight();
    lsbPlane = makePsramByteBufferNoThrow(planeBytes);
    if (lsbPlane) msbPlane = makePsramByteBufferNoThrow(planeBytes);
  }
  bool success = true;
  if (msbPlane) {
    const auto cancelled = [&cancel]() { return cancel.load(std::memory_order_acquire); };
    const bool wasAbsolute = renderer.grayPlanesAreAbsolute();
    renderer.setAbsoluteGrayPlanes(true);  // Direct takes complete planes
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      if (!success || cancelled()) break;
      renderer.setRenderMode(mode);
      renderer.beginStripTarget(mode == GfxRenderer::GRAYSCALE_LSB ? lsbPlane.get() : msbPlane.get(), 0,
                                renderer.getDisplayHeight());
      renderer.clearScreen();
      success = drawFrame();
      renderer.endStripTarget();
    }
    // These planes never reached the panel. Left set, the flag would make setRenderMode() ask the
    // driver for a gray cleanup, and a cancelled frame would turn the next refresh into a full one.
    renderer.setAbsoluteGrayPlanes(wasAbsolute);
    renderer.setRenderMode(GfxRenderer::BW);
    if (cancelled()) return true;  // the panel still shows the popup; the next screen repaints over it
    success = success && renderer.displayDirectGrayscaleBase();
    if (success) {
      renderer.copyGrayscalePlanes(lsbPlane.get(), msbPlane.get());
      renderer.displayGrayBuffer();
      // Popups and the cleanup need the B/W image.
      renderer.clearScreen();
      success = drawFrame();
      if (success) renderer.cleanupGrayscaleWithFrameBuffer();
    }
  } else {
    renderer.clearScreen();
    success = drawFrame();
  }
  if (!msbPlane && success && gray) {
    success = renderer.displayAbsoluteGrayscaleBase();
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      if (!success) break;
      renderer.clearScreen();
      renderer.setRenderMode(mode);
      success = drawFrame();
      if (!success) break;
      if (mode == GfxRenderer::GRAYSCALE_LSB)
        renderer.copyGrayscaleLsbBuffers();
      else
        renderer.copyGrayscaleMsbBuffers();
    }
    if (success) renderer.displayGrayBuffer();
    renderer.setRenderMode(GfxRenderer::BW);
    // Popups need the original B/W image, not the last gray selector plane.
    if (success) {
      renderer.clearScreen();
      success = drawFrame();
      if (success) renderer.cleanupGrayscaleWithFrameBuffer();
    }
  } else if (!msbPlane && success) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
  return success;
}
