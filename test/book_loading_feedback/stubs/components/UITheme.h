#pragma once
#include <GfxRenderer.h>
struct TestTheme {
  int draws = 0;
  void drawPopup(GfxRenderer&, const char*) { ++draws; }
};
extern TestTheme GUI;
struct UITheme {
  static void drawDeferredPopup(GfxRenderer& renderer, const char* message) { GUI.drawPopup(renderer, message); }
};
