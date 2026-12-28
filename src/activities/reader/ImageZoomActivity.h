#pragma once

#include <Epub/blocks/ImageBlock.h>
#include <Memory.h>

#include <atomic>

#include "ImageZoomGeometry.h"
#include "activities/Activity.h"

// Full-screen view of a book image. Touch: a tap steps the zoom around the finger, two fingers resize the image, one
// finger pans it. Buttons: Confirm steps the zoom, the other four pan. Back and the Home key return at any point.
//
// The main loop owns the view and publishes it; it never waits for the render lock, so input lands while an image is
// decoded. The render task owns the decoded pixels: a moving view draws them stretched on fast B/W refreshes, and once
// it rests for SETTLE_MS the image is decoded at the new size and shown in the reader's Images look.
class ImageZoomActivity final : public Activity {
 public:
  ImageZoomActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const ImageBlock& image);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  void onUserInput() override;
  void cancelOptionalRenderWork(const char*) override { cancel = true; }
  void onFrontlightPanelClosed() override { redraw(); }
  uint32_t msUntilTimedWork() const override;
  bool isReaderActivity() const override { return true; }
  // A pan or a pinch can look like the gestures reserved for the frontlight and Home. Block those only while a
  // finger is down: the Home key is not delivered at all to an activity that blocks global input.
  bool blocksGlobalInput() const override;

 private:
  // Zoom is in percent of the full-screen size; x, y is the image's top-left corner on the screen.
  struct View {
    int percent, x, y;
    bool operator==(const View&) const = default;
  };

  void redraw();
  void close();
  void setView(View next);
  void zoomAt(int percent, int x, int y);
  void pinchTo(int x1, int y1, int x2, int y2);
  void endPinch();
  bool loopTouch();
  bool loopButtons();
  ImageZoomGeometry::Size screen() const { return {renderer.getScreenWidth(), renderer.getScreenHeight()}; }

  bool loadPixels(int percent);
  void drawImage(const View& at);

  const ImageBlock image;
  ImageZoomGeometry::Size fitSize;  // fixed after onEnter()

  // Main loop only.
  View view{100, 0, 0};
  unsigned long viewChangedMs = 0;
  bool touching = false;
  bool dragging = false;
  int touchX = 0;
  int touchY = 0;
  bool pinching = false;
  bool pinchTracking = false;  // both fingers were on the screen on the previous loop
  unsigned long pinchSeenMs = 0;
  struct {
    int distance, centerX, centerY;
    View view;
  } pinchStart{};

  // Main loop to render task. The view's parts may tear: every write is followed by another draw.
  std::atomic<int> viewPercent{100};
  std::atomic<int> viewX{0};
  std::atomic<int> viewY{0};
  std::atomic<bool> settled{true};
  std::atomic<bool> needsRedraw{false};  // other update requests leave the image on screen as is
  std::atomic<bool> closing{false};
  std::atomic<bool> cancel{false};  // stops the running decode or gray draw

  // Render task to main loop.
  std::atomic<bool> hasPixels{false};
  std::atomic<bool> interrupted{false};  // `cancel` stopped a draw
  std::atomic<bool> restShown{false};    // the screen shows the current view as it rests
  std::atomic<bool> failed{false};       // nothing to show; the popup says so

  // Render task only. Packed 2-bit image at loadedPercent, up to 1.5 MB of PSRAM on a 480x800 screen.
  HeapByteBuffer pixels;
  int loadedPercent = 0;
  int failedPercent = 0;  // did not fit or decode: keep the stretched image instead of retrying
};
