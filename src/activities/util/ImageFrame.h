#pragma once

#include <atomic>
#include <cstdint>
#include <functional>

class GfxRenderer;

// The reader's Images choice as a DirectPixelWriter BW look (OFF for Gray, Placeholder and Suppress).
uint8_t readerImageLook();

// Draws a full-screen image with drawFrame() (called once per pass, always the whole frame) and shows it: gray passes
// when gray, else one FAST refresh. False when a draw failed. A true `cancel` stops it between passes, before the
// panel changes, on boards with Direct gray; that returns true.
bool showImageFrame(GfxRenderer& renderer, bool gray, const std::atomic<bool>& cancel,
                    const std::function<bool()>& drawFrame);
