#include <gtest/gtest.h>

#include "src/activities/reader/ImageZoomGeometry.h"

using namespace ImageZoomGeometry;

TEST(ImageZoomGeometry, FitKeepsAspectRatioAndEnlargesSmallImages) {
  const Size wide = fit({2000, 1000}, {480, 800});
  EXPECT_EQ(wide.width, 480);
  EXPECT_EQ(wide.height, 240);
  const Size tall = fit({100, 400}, {480, 800});
  EXPECT_EQ(tall.width, 200);
  EXPECT_EQ(tall.height, 800);
  const Size line = fit({30000, 1}, {480, 800});
  EXPECT_EQ(line.width, 480);
  EXPECT_EQ(line.height, 1);
  EXPECT_EQ(fit({0, 10}, {480, 800}).width, 0);
}

TEST(ImageZoomGeometry, ClampCentersSmallAndKeepsLargeCoveringScreen) {
  EXPECT_EQ(clampOrigin(-50, 240, 800), 280);
  EXPECT_EQ(clampOrigin(30, 960, 480), 0);
  EXPECT_EQ(clampOrigin(-900, 960, 480), -480);
  EXPECT_EQ(clampOrigin(-100, 960, 480), -100);
}

TEST(ImageZoomGeometry, ZoomKeepsTappedPointUnderFinger) {
  EXPECT_EQ(zoomOrigin(0, 480, 960, 480, 240), -240);
  EXPECT_EQ(zoomOrigin(-240, 960, 1920, 480, 100), -580);
  // Corners, and taps in the margin beside the image, stay within its edges.
  EXPECT_EQ(zoomOrigin(0, 480, 960, 480, 0), 0);
  EXPECT_EQ(zoomOrigin(280, 240, 960, 800, 790), -160);
  EXPECT_EQ(zoomOrigin(0, 0, 240, 800, 0), 280);
}

TEST(ImageZoomGeometry, ScalesFullScreenSizeByPercent) {
  const Size size = scaled({480, 321}, 150);
  EXPECT_EQ(size.width, 720);
  EXPECT_EQ(size.height, 481);
  EXPECT_EQ(scaled({480, 321}, 100).height, 321);
  EXPECT_EQ(scaled({3, 1}, 100).height, 1);
}

TEST(ImageZoomGeometry, PinchZoomFollowsFingerDistance) {
  EXPECT_EQ(pinchPercent(100, 200, 300, 300), 150);
  EXPECT_EQ(pinchPercent(150, 300, 200, 300), 100);
  // Never below the full-screen size or above the limit, and a zero start distance changes nothing.
  EXPECT_EQ(pinchPercent(150, 300, 100, 300), 100);
  EXPECT_EQ(pinchPercent(200, 100, 400, 300), 300);
  EXPECT_EQ(pinchPercent(170, 0, 400, 300), 170);
}

TEST(ImageZoomGeometry, PinchKeepsTheImagePointBetweenTheFingers) {
  // The fingers start around screen x 240, which is image pixel 300 of 720. Doubling the image puts that point at
  // pixel 600, so with the fingers at 250 the origin is 250 - 600.
  EXPECT_EQ(pinchOrigin(-60, 720, 240, 1440, 250, 480), -350);
  // The result is clamped like any origin: an edge never comes inside the screen, a small image is centered.
  EXPECT_EQ(pinchOrigin(0, 720, 10, 1440, 400, 480), 0);
  EXPECT_EQ(pinchOrigin(-60, 720, 240, 400, 250, 480), 40);
}

TEST(ImageZoomGeometry, TapStepsFromAnyPinchLevelAndWraps) {
  EXPECT_EQ(nextZoom(100), 200);
  EXPECT_EQ(nextZoom(150), 200);
  EXPECT_EQ(nextZoom(199), 200);
  EXPECT_EQ(nextZoom(200), 300);
  EXPECT_EQ(nextZoom(300), 400);
  EXPECT_EQ(nextZoom(400), 100);
}

TEST(ImageZoomGeometry, ButtonsPanEitherAxisAndStopAtTheEdges) {
  const Size screen{480, 800};
  const auto moved = panByButton({0, 0}, {960, 1600}, screen, 2, 1, 0);
  EXPECT_EQ(moved.x, -240);
  EXPECT_EQ(moved.y, 0);
  EXPECT_EQ(panByButton({0, -790}, {480, 1600}, screen, 2, 1, 0).y, -800);
  EXPECT_EQ(panByButton({-400, 0}, {1920, 800}, screen, 4, 0, -1).x, -240);
  EXPECT_EQ(panByButton({-20, 0}, {1440, 800}, screen, 3, -1, 0).x, 0);
}
