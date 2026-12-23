#pragma once

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <vector>

// Byte offsets of a text file's pages, measured front to back. Until complete,
// the last offset starts a page whose end is not known yet.
struct TxtPageIndex {
  std::vector<size_t> offsets;
  bool complete = false;

  void reset(const size_t fileSize) {
    offsets.assign(1, 0);
    complete = fileSize == 0;
  }

  // `next`: where the page starting at the last offset ends.
  void append(const size_t next, const size_t fileSize) {
    if (next >= fileSize) {
      complete = true;
    } else {
      offsets.push_back(next);
    }
  }

  // True when the page holding `offset` is known.
  bool covers(const size_t offset) const { return complete || (!offsets.empty() && offsets.back() >= offset); }

  int pageAt(const size_t offset) const {
    const auto next = std::upper_bound(offsets.begin(), offsets.end(), offset);
    return std::max(0, static_cast<int>(next - offsets.begin()) - 1);
  }

  // Exact once complete, else an estimate from the average page so far.
  int totalPages(const size_t fileSize) const {
    const size_t known = offsets.size();
    if (complete || known < 2) return static_cast<int>(known);
    const uint64_t estimate = static_cast<uint64_t>(fileSize) * (known - 1) / offsets.back();
    return static_cast<int>(std::clamp<uint64_t>(estimate, known, INT_MAX));
  }
};
