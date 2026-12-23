#pragma once

#include <algorithm>

// How a reading position turns into a shown percentage: 100% only on the last page.
namespace EpubDisplayProgress {

constexpr bool isFinalPage(const int spine, const int spineCount, const int page, const int pageCount,
                           const bool completeLayout) {
  return completeLayout && spineCount > 0 && spine == spineCount - 1 && pageCount > 0 && page == pageCount - 1;
}

constexpr float pageEndFraction(const int page, const int pageCount) {
  return pageCount > 0 ? std::clamp((static_cast<float>(page) + 1.0f) / static_cast<float>(pageCount), 0.0f, 1.0f)
                       : 0.0f;
}

// Only lowers a value that would round up to 100 with this many decimals.
constexpr float percent(const float value, const bool finalPage, const int precision) {
  if (finalPage) return 100.0f;
  const double step = precision <= 0 ? 1.0 : precision == 1 ? 0.1 : 0.01;
  return static_cast<double>(value) >= 100.0 - step / 2 ? static_cast<float>(100.0 - step)
                                                        : std::clamp(value, 0.0f, 100.0f);
}

// A stored percentage as a whole number. Stored values have two decimals, so 100 is the last page.
constexpr int wholePercent(const float value) { return static_cast<int>(percent(value, value >= 99.995f, 0) + 0.5f); }

}  // namespace EpubDisplayProgress
