#pragma once

#include <cstdint>
#include <string>

// Atkinson drops a quarter of the error (crisp, flat shadows and highlights);
// PreserveTones diffuses all of it.
enum class MonoDither : uint8_t { Atkinson, PreserveTones };

// Cover grid thumbs are dithered differently from the other thumbs of the same size, so they have their own files.
inline std::string coverGridThumbnailPath(std::string path) {
  if (path.size() < 4 || path.compare(path.size() - 4, 4, ".bmp") != 0) return {};
  path.insert(path.size() - 4, "_grid_v1");
  return path;
}
