#pragma once

#include <cstdint>

class GfxRenderer;

// Passed by value through the loader/reader handoff. Check only between loading
// stages, while the framebuffer is available and before painting page contents.
class BookLoadingFeedback {
  uint32_t startedAt = 0;
  bool pending = false;
  bool shown = false;
  int8_t indexingOrientation = -1;  // of the Indexing popup on the panel; -1 = none

 public:
  static constexpr uint32_t DELAY_MS = 300;

  void start(uint32_t now) {
    startedAt = now;
    pending = true;
    shown = false;
    indexingOrientation = -1;
  }
  void finish() {
    pending = false;
    shown = false;
    indexingOrientation = -1;
  }
  bool isDue(uint32_t now) const { return pending && uint32_t(now - startedAt) >= DELAY_MS; }
  bool showIfDue(GfxRenderer& renderer);
  // Cancels a later Loading notice; replaces a visible one, which may have another size or orientation.
  // Draws nothing while an equal Indexing popup is still on the panel. The panel runs the waveform
  // while the caller works on; the next display call finishes it.
  void showIndexing(GfxRenderer& renderer);
};
