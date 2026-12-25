#pragma once
#include <EpdFontFamily.h>

#include <map>

class GfxRenderer {
 public:
  using FilenameFallbackLoader = void (*)(GfxRenderer& owner, const GfxRenderer& target, int fontId, const char* text,
                                          uint32_t cp, EpdFontFamily::Style style);
  unsigned bindings = 0;
  std::map<int, EpdFontFamily> fonts;
  FilenameFallbackLoader loader = nullptr;

  const std::map<int, EpdFontFamily>& getFontMap() const { return fonts; }
  void setFilenameFallbackLoader(FilenameFallbackLoader value) { loader = value; }
  void clearFilenameFallbacks() { bindings = 0; }
  bool setFilenameFallback(int, const EpdFont* regular, const EpdFont*) {
    if (!regular) return false;
    ++bindings;
    return true;
  }
};
