#pragma once

#include <strings.h>

#include <string_view>

namespace FsHelpers {

// OS and device metadata folders. SdFat opens names case-insensitively, so match
// them that way, and only as complete names: XTCacheArchive stays visible.
inline bool isHiddenItem(const std::string_view name) {
  const auto is = [name](const std::string_view item) {
    return name.size() == item.size() && strncasecmp(name.data(), item.data(), item.size()) == 0;
  };
  return is("System Volume Information") || is("XTCache");
}

}  // namespace FsHelpers
