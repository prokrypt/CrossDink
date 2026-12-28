#include "ImageZoomActivity.h"

#include <Epub/converters/DirectPixelWriter.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <MemoryBudget.h>
#include <PoolBudget.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/util/ImageFrame.h"
#include "components/UITheme.h"

using ImageZoomGeometry::Size;

namespace {
constexpr int MAX_ZOOM_PERCENT = 400;
constexpr int SNAP_TO_FIT_PERCENT = 105;  // a pinch that ends below it fits the image to the screen
constexpr int DRAG_SLOP_PX = 28;
constexpr unsigned long PINCH_END_MS = 150;  // one finger may lift first, or the controller lose one for a moment
constexpr unsigned long SETTLE_MS = 300;

HeapByteBuffer allocatePixels(const size_t bytes) {
  // The simulator has no PSRAM; the firmware must not put this in internal RAM.
  if (!psramHeapAvailable()) return makeDefaultByteBufferNoThrow(bytes);
  if (!MemoryBudget::canAllocatePsram(bytes + MemoryBudget::JPEG_DECODER_APPROX_BYTES)) return {};
  return makePsramByteBufferNoThrow(bytes);
}

// Draws packed 2-bit pixels stretched from `source` to `target` size, nearest pixel: rough, while the view moves.
void drawStretched(GfxRenderer& renderer, const uint8_t* pixels, const Size source, const Size target, const int x,
                   const int y) {
  const int left = std::max(x, 0);
  const int right = std::min(x + target.width, renderer.getScreenWidth());
  const int bottom = std::min(y + target.height, renderer.getScreenHeight());
  const size_t stride = (source.width + 3) / 4;
  // Source column = (column - x) * source width / target width, as 16.16 fixed point.
  const uint32_t step = (static_cast<uint32_t>(source.width) << 16) / target.width;
  DirectPixelWriter writer;
  writer.init(renderer);
  for (int row = std::max(y, 0); row < bottom; ++row) {
    const uint8_t* from = pixels + static_cast<size_t>(row - y) * source.height / target.height * stride;
    writer.beginRow(row);
    uint32_t at = static_cast<uint32_t>(left - x) * step;
    for (int column = left; column < right; ++column, at += step) {
      const uint32_t sourceX = at >> 16;
      writer.writePixel(column, (from[sourceX >> 2] >> (6 - (sourceX & 3) * 2)) & 3);
    }
  }
}
}  // namespace

ImageZoomActivity::ImageZoomActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const ImageBlock& image)
    : Activity("ImageZoom", renderer, mappedInput), image(image) {}

void ImageZoomActivity::onEnter() {
  Activity::onEnter();
  // Touch works here, and the left-edge swipe is Back, whatever the reader's touch settings.
  mappedInput.setReaderMode(false);
  fitSize = ImageZoomGeometry::fit({image.getWidth(), image.getHeight()}, screen());
  // Buttons have no fit step of their own: the page already shows the whole image.
  view.percent = mappedInput.hasTouchHardware() ? 100 : 200;
  const Size size = ImageZoomGeometry::scaled(fitSize, view.percent);
  view.x = (screen().width - size.width) / 2;
  view.y = (screen().height - size.height) / 2;
  viewPercent = view.percent;
  viewX = view.x;
  viewY = view.y;
  redraw();
}

void ImageZoomActivity::onExit() {
  mappedInput.setReaderMode(true);
  Activity::onExit();
}

bool ImageZoomActivity::blocksGlobalInput() const {
  int x = 0;
  int y = 0;
  int x2 = 0;
  int y2 = 0;
  if (pinching || mappedInput.getTwoFingerTouch(x, y, x2, y2)) return true;
  return view.percent > 100 && (mappedInput.isScreenTouchHeld(x, y) || mappedInput.wasScreenTouchReleased());
}

// Input likely moves the view: a decode for the old one would only delay it.
void ImageZoomActivity::onUserInput() {
  if (hasPixels) cancel = true;
}

uint32_t ImageZoomActivity::msUntilTimedWork() const {
  if (interrupted) return 0;
  if (settled) return UINT32_MAX;
  const unsigned long elapsed = millis() - viewChangedMs;
  return elapsed >= SETTLE_MS ? 0 : SETTLE_MS - elapsed;
}

void ImageZoomActivity::redraw() {
  needsRedraw = true;
  requestUpdate();
}

void ImageZoomActivity::close() {
  closing = true;
  cancel = true;
  finish();
}

void ImageZoomActivity::setView(const View next) {
  if (next == view) return;
  view = next;
  viewPercent = next.percent;
  viewX = next.x;
  viewY = next.y;
  settled = false;
  viewChangedMs = millis();
  // The first decode serves any view, stretched.
  if (hasPixels) cancel = true;
  redraw();
}

void ImageZoomActivity::zoomAt(const int percent, const int x, const int y) {
  const Size from = ImageZoomGeometry::scaled(fitSize, view.percent);
  const Size to = ImageZoomGeometry::scaled(fitSize, percent);
  setView({percent, ImageZoomGeometry::zoomOrigin(view.x, from.width, to.width, screen().width, x),
           ImageZoomGeometry::zoomOrigin(view.y, from.height, to.height, screen().height, y)});
}

void ImageZoomActivity::loop() {
  if (failed) {
    int x = 0;
    int y = 0;
    if (mappedInput.wasScreenTapped(x, y) || mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      close();
    }
    return;
  }
  // At full-screen size a left-edge swipe is Back; in a zoomed image it is a pan.
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      !(view.percent > 100 && mappedInput.wasLeftEdgeGesture())) {
    close();
    return;
  }
  if (mappedInput.hasTouchHardware() ? loopTouch() : loopButtons()) return;

  if (interrupted.exchange(false)) {
    if (!hasPixels) {
      redraw();
    } else {
      settled = false;
      viewChangedMs = millis();
    }
  }
  if (settled || millis() - viewChangedMs < SETTLE_MS) return;
  settled = true;
  if (!restShown) redraw();
}

// True while a finger is down or a tap changed the view.
bool ImageZoomActivity::loopTouch() {
  int x = 0;
  int y = 0;
  int x2 = 0;
  int y2 = 0;
  if (mappedInput.getTwoFingerTouch(x, y, x2, y2)) {
    pinchTo(x, y, x2, y2);
    return true;
  }
  if (pinching) {
    pinchTracking = false;
    if (mappedInput.wasScreenTouchReleased() || millis() - pinchSeenMs >= PINCH_END_MS) endPinch();
    return true;
  }
  if (!dragging && mappedInput.wasScreenTapped(x, y)) {
    touching = false;
    zoomAt(ImageZoomGeometry::nextZoom(view.percent), x, y);
    return true;
  }
  if (!mappedInput.isScreenTouchHeld(x, y)) {
    touching = false;
    dragging = false;
    return false;
  }
  if (!touching) {
    touching = true;
    touchX = x;
    touchY = y;
  }
  if (view.percent == 100) return true;
  if (!dragging && std::abs(x - touchX) < DRAG_SLOP_PX && std::abs(y - touchY) < DRAG_SLOP_PX) return true;
  dragging = true;
  const Size size = ImageZoomGeometry::scaled(fitSize, view.percent);
  setView({view.percent, ImageZoomGeometry::clampOrigin(view.x + x - touchX, size.width, screen().width),
           ImageZoomGeometry::clampOrigin(view.y + y - touchY, size.height, screen().height)});
  touchX = x;
  touchY = y;
  return true;
}

void ImageZoomActivity::pinchTo(const int x1, const int y1, const int x2, const int y2) {
  pinchSeenMs = millis();
  // The contact belongs to the viewer from here on: it must not end as a tap, a drag or a global two-finger gesture.
  if (!pinching) mappedInput.suppressCurrentTouchContact();
  pinching = true;
  touching = false;
  dragging = false;
  const int centerX = (x1 + x2) / 2;
  const int centerY = (y1 + y2) / 2;
  const int distance = static_cast<int>(std::hypot(x2 - x1, y2 - y1));
  if (!pinchTracking) {
    // Also after a finger was lost for a moment: carry on from the size on screen.
    pinchTracking = true;
    pinchStart = {distance, centerX, centerY, view};
    return;
  }
  const int percent =
      ImageZoomGeometry::pinchPercent(pinchStart.view.percent, pinchStart.distance, distance, MAX_ZOOM_PERCENT);
  const Size from = ImageZoomGeometry::scaled(fitSize, pinchStart.view.percent);
  const Size to = ImageZoomGeometry::scaled(fitSize, percent);
  setView({percent,
           ImageZoomGeometry::pinchOrigin(pinchStart.view.x, from.width, pinchStart.centerX, to.width, centerX,
                                          screen().width),
           ImageZoomGeometry::pinchOrigin(pinchStart.view.y, from.height, pinchStart.centerY, to.height, centerY,
                                          screen().height)});
}

void ImageZoomActivity::endPinch() {
  pinching = false;
  pinchTracking = false;
  if (view.percent < SNAP_TO_FIT_PERCENT) zoomAt(100, 0, 0);
}

// True when a button changed the view.
bool ImageZoomActivity::loopButtons() {
  using Button = MappedInputManager::Button;
  if (mappedInput.wasReleased(Button::Confirm)) {
    zoomAt(ImageZoomGeometry::nextZoom(view.percent), screen().width / 2, screen().height / 2);
    return true;
  }
  const int dx = mappedInput.wasReleased(Button::Right) - mappedInput.wasReleased(Button::Left);
  const int dy = mappedInput.wasReleased(Button::Down) - mappedInput.wasReleased(Button::Up);
  if (!dx && !dy) return false;
  const auto origin = ImageZoomGeometry::panByButton({view.x, view.y}, ImageZoomGeometry::scaled(fitSize, view.percent),
                                                     screen(), view.percent / 100, dx, dy);
  setView({view.percent, origin.x, origin.y});
  return true;
}

bool ImageZoomActivity::loadPixels(const int percent) {
  const Size size = ImageZoomGeometry::scaled(fitSize, percent);
  const size_t bytes = ImageBlock::packedBytes(size.width, size.height);
  HeapByteBuffer next = allocatePixels(bytes);
  if (!next) {
    LOG_ERR("ZOOM", "No memory for %dx%d (%u bytes)", size.width, size.height, static_cast<unsigned>(bytes));
    return false;
  }
  if (!image.decodePixels(renderer, size.width, size.height, next.get(), cancel)) {
    if (!cancel) LOG_ERR("ZOOM", "Decode failed at %dx%d", size.width, size.height);
    return false;
  }
  pixels = std::move(next);
  loadedPercent = percent;
  hasPixels = true;
  return true;
}

void ImageZoomActivity::drawImage(const View& at) {
  const Size size = ImageZoomGeometry::scaled(fitSize, at.percent);
  if (loadedPercent == at.percent) {
    ImageBlock::drawPixels(renderer, pixels.get(), size.width, size.height, at.x, at.y);
  } else {
    drawStretched(renderer, pixels.get(), ImageZoomGeometry::scaled(fitSize, loadedPercent), size, at.x, at.y);
  }
  if (renderer.getRenderMode() == GfxRenderer::BW) {
    renderer.preserveImagePolarity(at.x, at.y, size.width, size.height);
  }
  if (mappedInput.hasTouchHardware()) return;
  static constexpr const char* NEXT_ZOOM[] = {"1x", "2x", "3x", "4x"};
  const auto labels = mappedInput.mapLabels(mappedInput.withBackArrow(tr(STR_BACK)),
                                            NEXT_ZOOM[ImageZoomGeometry::nextZoom(at.percent) / 100 - 1], "<", ">");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void ImageZoomActivity::render(RenderLock&&) {
  if (failed || !needsRedraw.exchange(false)) return;
  restShown = false;
  cancel = false;
  if (closing) return;  // checked after the reset: close() sets it before `cancel`
  const View at{viewPercent, viewX, viewY};
  const bool resting = settled;

  const auto stopped = [this]() {
    if (cancel) interrupted = true;
    return cancel.load();
  };
  const uint8_t look = readerImageLook();
  const bool blackAndWhite = look == DirectPixelWriter::BW_IMAGES_DARK || look == DirectPixelWriter::BW_IMAGES_BW;
  int drawn = 0;
  const auto show = [&](const uint8_t bwImages, const bool gray) {
    DirectPixelWriter::bwImages = bwImages;
    const bool shown = showImageFrame(renderer, gray, cancel, [&]() {
      drawImage(at);
      ++drawn;
      return true;
    });
    DirectPixelWriter::bwImages = DirectPixelWriter::BW_IMAGES_OFF;
    if (!shown) LOG_ERR("ZOOM", "Could not show the image");
  };
  const auto showMoving = [&]() { show(blackAndWhite ? look : DirectPixelWriter::BW_IMAGES_BW, false); };

  if (!pixels) {
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    if (!loadPixels(at.percent)) {
      if (stopped()) return;
      GUI.drawPopup(renderer, tr(STR_PAGE_LOAD_ERROR));
      failed = true;
      return;
    }
  }
  if (!resting) {
    showMoving();
    restShown = blackAndWhite && loadedPercent == at.percent;
    return;
  }
  if (loadedPercent != at.percent && failedPercent != at.percent && !loadPixels(at.percent)) {
    if (stopped()) return;
    failedPercent = at.percent;  // stays stretched
  }
  if (needsRedraw) return;  // the view moved on meanwhile

  // Gray only where one Direct refresh shows it, so a view that comes to rest never flashes; not in Night Mode,
  // which has no gray. Dithered otherwise.
  const bool gray =
      look == DirectPixelWriter::BW_IMAGES_OFF && renderer.supportsDirectGrayscale() && !SETTINGS.screenInverted;
  show(look == DirectPixelWriter::BW_IMAGES_OFF && !gray ? DirectPixelWriter::BW_IMAGES_DITHER : look, gray);
  if (gray && drawn < 3 && stopped()) return;  // the third draw follows the refresh
  restShown = true;
}
