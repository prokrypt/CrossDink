#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

// Names the compiled cache of one ordered list of stylesheets. Keyed by content,
// so generators that copy one stylesheet per chapter still compile it once.
class ChapterCssKey {
  uint64_t hash_ = 14695981039346656037ULL;

 public:
  void add(const uint32_t crc32, const uint32_t size) {
    for (const uint32_t value : {crc32, size}) hash_ = (hash_ ^ value) * 1099511628211ULL;
  }
  std::string dir(const std::string& cachePath) const {
    char name[17];
    snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash_));
    return cachePath + "/chapter_css/" + name;
  }
  // Empty file: the book-wide cache was compiled from exactly this list, so chapters read that one.
  std::string bookMarker(const std::string& cachePath) const { return dir(cachePath) + ".book"; }
};
