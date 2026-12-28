#pragma once

#include <algorithm>
#include <cstdint>

// Placement math for the full-screen image viewer, per axis where possible. Origins are screen coordinates of the
// image's top-left corner, so a zoomed image usually has negative ones.
namespace ImageZoomGeometry {

constexpr int nextZoom(int percent) {
  if (percent < 200) return 200;
  if (percent < 300) return 300;
  return percent < 400 ? 400 : 100;
}

struct Size {
  int width = 0;
  int height = 0;
};

struct Origin {
  int x, y;
};

// Largest size with the image's aspect ratio that fits the screen. Small images are enlarged.
constexpr Size fit(const Size image, const Size screen) {
  if (image.width <= 0 || image.height <= 0) return {};
  if (static_cast<int64_t>(image.width) * screen.height >= static_cast<int64_t>(image.height) * screen.width) {
    const int height = static_cast<int>(static_cast<int64_t>(image.height) * screen.width / image.width);
    return {screen.width, std::max(1, height)};
  }
  const int width = static_cast<int>(static_cast<int64_t>(image.width) * screen.height / image.height);
  return {std::max(1, width), screen.height};
}

// Center an image smaller than the screen; otherwise never pull its edge inside the screen.
constexpr int clampOrigin(const int origin, const int size, const int screen) {
  if (size <= screen) return (screen - size) / 2;
  return std::clamp(origin, screen - size, 0);
}

// If only one axis scrolls, either pair of buttons controls that axis.
constexpr Origin panByButton(Origin origin, Size image, Size screen, int level, int dx, int dy) {
  if (image.width <= screen.width && dx) dy = dx;
  if (image.height <= screen.height && dy) dx = dy;
  const int divisor = level + 2;
  return {clampOrigin(origin.x - dx * screen.width * 2 / divisor, image.width, screen.width),
          clampOrigin(origin.y - dy * screen.height * 2 / divisor, image.height, screen.height)};
}

// Origin after resizing that keeps the tapped image point under the finger.
constexpr int zoomOrigin(const int origin, const int oldSize, const int newSize, const int screen, const int tap) {
  if (oldSize <= 0) return clampOrigin(0, newSize, screen);
  const int point = std::clamp(tap - origin, 0, oldSize);
  return clampOrigin(tap - static_cast<int>(static_cast<int64_t>(point) * newSize / oldSize), newSize, screen);
}

// Size at a zoom given in percent of the full-screen size.
constexpr Size scaled(const Size fitted, const int percent) {
  return {std::max(1, fitted.width * percent / 100), std::max(1, fitted.height * percent / 100)};
}

// Zoom while two fingers move: the zoom at the start times the change in the distance between the fingers.
constexpr int pinchPercent(const int startPercent, const int startDistance, const int distance, const int maxPercent) {
  if (startDistance <= 0) return startPercent;
  return std::clamp(static_cast<int>(static_cast<int64_t>(startPercent) * distance / startDistance), 100, maxPercent);
}

// Origin that keeps the image point found between the fingers at the start between them, as the image is resized
// and the fingers move.
constexpr int pinchOrigin(const int startOrigin, const int startSize, const int startCenter, const int size,
                          const int center, const int screen) {
  if (startSize <= 0) return clampOrigin(0, size, screen);
  const int64_t point = static_cast<int64_t>(startCenter - startOrigin) * size / startSize;
  return clampOrigin(center - static_cast<int>(point), size, screen);
}

}  // namespace ImageZoomGeometry
