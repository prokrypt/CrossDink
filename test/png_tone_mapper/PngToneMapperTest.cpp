#include <ImageToneMapper.h>
#include <gtest/gtest.h>

#include <vector>

#include "lib/Epub/Epub/converters/PngToneMapperPolicy.h"

namespace {
struct Output {
  int rows = 0;
  std::vector<uint8_t> levels;
  static void sink(void* context, int y, const uint8_t* row, int width) {
    auto& out = *static_cast<Output*>(context);
    EXPECT_EQ(y, out.rows++);
    out.levels.insert(out.levels.end(), row, row + width);
  }
};
}  // namespace

TEST(PngToneMapper, AveragesOnlyDownscalesWithinTheSampleCounter) {
  using PngToneMapperPolicy::admits;
  EXPECT_TRUE(admits(800, 600, 400, 300));
  EXPECT_FALSE(admits(800, 600, 800, 600));
  EXPECT_FALSE(admits(800, 600, 900, 300));
  EXPECT_FALSE(admits(800, 600, 400, 0));
  EXPECT_TRUE(admits(255, 257, 1, 1));  // 65535 samples exactly
  EXPECT_FALSE(admits(256, 256, 1, 1));
  EXPECT_FALSE(admits(INT32_MAX, INT32_MAX, 1, 1));
}

TEST(PngToneMapper, ThinLinesAndCheckerboardStayGray) {
  for (bool checkerboard : {false, true}) {
    freeink::ImageToneMapper mapper;
    Output output;
    ASSERT_TRUE(mapper.begin(8, 8, 4, 4, 4, Output::sink, &output));
    uint8_t row[8];
    for (int y = 0; y < 8; ++y) {
      for (int x = 0; x < 8; ++x) row[x] = ((x + (checkerboard ? y : 0)) & 1) ? 255 : 0;
      mapper.addSourceRow(row);
    }
    mapper.finish();
    mapper.finish();
    EXPECT_EQ(output.rows, 4);
    ASSERT_EQ(output.levels.size(), 16u);
    for (auto level : output.levels) EXPECT_TRUE(level == 1 || level == 2);
  }
}

TEST(PngToneMapper, NonIntegerBinsAndLastRowAreFullyAveraged) {
  freeink::ImageToneMapper mapper;
  Output output;
  ASSERT_TRUE(mapper.begin(5, 3, 2, 2, 4, Output::sink, &output));
  // First output pixel sees 0+0+255 => 85, second sees 255+85 => 170.
  const uint8_t top[] = {0, 0, 255, 255, 85};
  mapper.addSourceRow(top);
  mapper.addSourceRow(top);
  const uint8_t bottom[] = {255, 255, 255, 0, 0};
  mapper.addSourceRow(bottom);
  mapper.finish();
  EXPECT_EQ(output.levels, (std::vector<uint8_t>{1, 2, 3, 0}));
}
