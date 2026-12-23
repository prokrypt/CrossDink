#pragma once

// Auto-fit line spacing of a TXT page: the page keeps its lines, and a gap smaller than one row
// below them is spread between the rows.
namespace txt_line_spacing {
constexpr int gap(const int viewport, const int contentBottom, const int rowHeight, const int rows,
                  const bool fullPage) {
  const int spare = viewport - contentBottom;
  return fullPage && rows > 1 && spare > 0 && spare < rowHeight ? spare : 0;
}

constexpr int extraAfter(const int row, const int rows, const int gap) {
  if (rows <= 1 || row >= rows - 1) return 0;
  return (row + 1) * gap / (rows - 1) - row * gap / (rows - 1);
}
}  // namespace txt_line_spacing
