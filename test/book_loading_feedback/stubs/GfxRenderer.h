#pragma once
class GfxRenderer {
 public:
  bool available = true;
  int clears = 0;
  int orientation = 0;
  int getOrientation() const { return orientation; }
  bool hasFrameBuffer() const { return available; }
  void clearScreen() { ++clears; }
};
