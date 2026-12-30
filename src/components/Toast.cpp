#include "Toast.h"

#include <Arduino.h>
#include <GfxRenderer.h>

#include "fontIds.h"

namespace {
constexpr int PAD_X = 20;
constexpr int PAD_Y = 12;
unsigned long heldAt = 0;  // 0 = no hold
int coveredW = 0;          // widest toast drawn since the last frame render
}  // namespace

namespace Toast {

Rect bounds(const GfxRenderer& renderer, const char* msg) {
  const int w = renderer.getTextWidth(UI_10_FONT_ID, msg) + PAD_X * 2;
  const int h = renderer.getLineHeight(UI_10_FONT_ID) + PAD_Y * 2;
  return Rect((renderer.getScreenWidth() - w) / 2, (renderer.getScreenHeight() - h) / 2, w, h);
}

void draw(const GfxRenderer& renderer, const char* msg, const bool black) {
  Rect r = bounds(renderer, msg);
  // Every toast shares one centered spot, so a new one grows to cover any still
  // in the frame and replaces it whole instead of leaving its edges showing.
  if (coveredW > r.width) {
    r.width = coveredW;
    r.x = (renderer.getScreenWidth() - r.width) / 2;  // same rounding as bounds()
  }
  coveredW = r.width;
  renderer.fillRect(r.x, r.y, r.width, r.height, black);
  renderer.drawRect(r.x, r.y, r.width, r.height, !black);
  const int textX = r.x + (r.width - renderer.getTextWidth(UI_10_FONT_ID, msg)) / 2;
  renderer.drawText(UI_10_FONT_ID, textX, r.y + PAD_Y, msg, !black);
}

void show(const GfxRenderer& renderer, const char* msg, const bool black) {
  draw(renderer, msg, black);
  renderer.displayBuffer();
  heldAt = millis() | 1;
}

bool holding() {
  // Signed: the `| 1` can put heldAt a millisecond ahead of the clock, and unsigned that reads as long over.
  if (heldAt != 0 && static_cast<int32_t>(millis() - heldAt) >= static_cast<int32_t>(DURATION_MS)) heldAt = 0;
  return heldAt != 0;
}

void release() { heldAt = 0; }

void beginFrame() { coveredW = 0; }

}  // namespace Toast
