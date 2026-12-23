#pragma once

#include <HalGPIO.h>

#include "AppCapabilities.h"

inline bool deviceHasEdgeSideButtons(const HalGPIO& gpio) {
#ifdef SIMULATOR
  return gpio.deviceIsX3();
#else
  return gpio.hasEdgeSideButtons();
#endif
}

// Portrait side-button geometry for orientation-aware menu and slider input.
// Keep the legacy side-button hint layout separate.
inline bool deviceUsesHorizontalSideButtonsForMenus(const HalGPIO& gpio) {
#if defined(SIMULATOR_DEVICE_X4_PRO) || defined(SIMULATOR_DEVICE_X4_CLASSIC)
  return true;
#else
  return deviceHasEdgeSideButtons(gpio) || gpio.deviceIsX3();
#endif
}

// Directional/Legacy menu navigation changes button behavior wherever the
// side buttons move between tabs or front buttons exist (X4 Pro, X4 Classic).
inline bool deviceHasMenuNavigationSetting(const HalGPIO& gpio) {
#if CROSSDINK_APP_CAP_TOUCH
  return deviceUsesHorizontalSideButtonsForMenus(gpio) || !gpio.hasTouch();
#else
  (void)gpio;
  return true;
#endif
}

// Page turn preferences per direction need known side-button geometry; the
// front keys of these readers are indexed in their portrait order.
inline bool deviceSupportsPageTurnDirections(const HalGPIO& gpio) {
  return deviceUsesHorizontalSideButtonsForMenus(gpio);
}

inline bool deviceUsesSideButtonHintGutters(const HalGPIO& gpio) {
  if (!deviceHasEdgeSideButtons(gpio)) return false;
#if CROSSDINK_APP_CAP_TOUCH
  return !gpio.hasTouch();
#else
  return true;
#endif
}

// Touch readers can safely dedicate both side buttons to a chord because Back
// and Confirm remain available on-screen. X4 Classic has the same two edge
// buttons plus a separate four-button front cluster, so it has the same escape
// path without a touchscreen.
inline bool deviceSupportsSideButtonChord(const HalGPIO& gpio) {
#if CROSSDINK_APP_DEVICE_X4CLASSIC || defined(SIMULATOR_DEVICE_X4_CLASSIC)
  return true;
#else
  return gpio.hasTouch();
#endif
}
