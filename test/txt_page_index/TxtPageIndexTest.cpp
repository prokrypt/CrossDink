#include <TxtPageIndex.h>
#include <gtest/gtest.h>

namespace {
constexpr size_t FILE_SIZE = 975;  // ten pages of 100 bytes, the last one short

TxtPageIndex measured(const int pages) {
  TxtPageIndex index;
  index.reset(FILE_SIZE);
  for (int i = 1; i <= pages; ++i) index.append(i * 100, FILE_SIZE);
  return index;
}
}  // namespace

TEST(TxtPageIndexTest, StartsAtTheFirstPage) {
  const auto index = measured(0);
  EXPECT_FALSE(index.complete);
  EXPECT_EQ(index.totalPages(FILE_SIZE), 1);
  EXPECT_TRUE(index.covers(0));
  EXPECT_FALSE(index.covers(1));  // the first page's end is not known yet
  EXPECT_EQ(index.pageAt(0), 0);
}

TEST(TxtPageIndexTest, EstimatesUntilTheEndIsReached) {
  auto index = measured(4);
  EXPECT_FALSE(index.complete);
  EXPECT_EQ(index.totalPages(FILE_SIZE), 9);
  EXPECT_TRUE(index.covers(400));
  EXPECT_FALSE(index.covers(401));
  EXPECT_EQ(index.pageAt(250), 2);

  index = measured(10);
  EXPECT_TRUE(index.complete);
  EXPECT_EQ(index.offsets.size(), 10u);
  EXPECT_EQ(index.totalPages(FILE_SIZE), 10);
  EXPECT_TRUE(index.covers(974));
  EXPECT_EQ(index.pageAt(974), 9);
}

TEST(TxtPageIndexTest, EstimateIsNeverBelowTheKnownPages) {
  TxtPageIndex index;
  index.reset(1000);
  index.append(900, 1000);
  index.append(910, 1000);
  index.append(920, 1000);
  EXPECT_EQ(index.totalPages(1000), 4);
}

TEST(TxtPageIndexTest, EmptyFileIsOneCompletePage) {
  TxtPageIndex index;
  index.reset(0);
  EXPECT_TRUE(index.complete);
  EXPECT_EQ(index.totalPages(0), 1);
  EXPECT_EQ(index.pageAt(0), 0);
}
