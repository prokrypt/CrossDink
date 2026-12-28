#pragma once

#include <algorithm>
#include <string_view>

#include "network/ProtectedPaths.h"

namespace dessenpath {

// Guest paths are interpreted by case-insensitive FAT. Reject ambiguous names
// rather than normalizing them into a potentially different, protected file.
inline bool canonical(std::string_view path, const size_t maxLength = 255) {
  if (path.empty() || path.front() != '/' || path.size() > maxLength) return false;
  if (path == "/") return true;
  path.remove_prefix(1);
  while (!path.empty()) {
    const size_t slash = path.find('/');
    const auto part = path.substr(0, slash);
    if (part.empty() || part.front() == ' ' || part.back() == ' ' || part.back() == '.' ||
        protectedpaths::isShortAlias(part.data(), part.data() + part.size()) ||
        std::any_of(part.begin(), part.end(), [](const unsigned char c) {
          return c < 32 || c == 127 || std::string_view("\\:*?\"<>|").find(c) != std::string_view::npos;
        }))
      return false;
    if (slash == std::string_view::npos) return true;
    path.remove_prefix(slash + 1);
  }
  return false;  // trailing slash
}

inline bool isOrInDirectory(const std::string_view path, const std::string_view dir) {
  return path.size() >= dir.size() && (path.size() == dir.size() || path[dir.size()] == '/') &&
         strncasecmp(path.data(), dir.data(), dir.size()) == 0;
}

// Apps may use their own folder and ordinary user-visible files, but not the
// settings, credential, cache, log, other plugin or installation metadata trees.
inline bool allowed(const char* path, const std::string_view ownDir, const bool writing, const size_t maxLength = 255) {
  if (!path || !canonical(path, maxLength) || protectedpaths::isSensitivePath(path, writing)) return false;
  const std::string_view value(path);
  if (value == "/") return !writing;
  if (!ownDir.empty() && isOrInDirectory(value, ownDir)) {
    if (!writing) return true;
    if (value.size() == ownDir.size()) return false;
    const char* rest = path + ownDir.size() + 1;
    return rest[0] != '.' && strcasecmp(rest, "app.bin") && strcasecmp(rest, "manifest.json") &&
           strcasecmp(rest, "device.json") && strcasecmp(rest, "plugin.js");
  }
  // Hidden folders, /.crossdink and /.crosspoint among them, fail the name check.
  // /debug holds the Goodies remote's token.
  return !isOrInDirectory(value, "/plugins") && !isOrInDirectory(value, "/debug") &&
         !protectedpaths::hasProtectedName(value, false);
}

}  // namespace dessenpath
