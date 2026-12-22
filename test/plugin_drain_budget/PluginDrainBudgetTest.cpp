#include <gtest/gtest.h>

#include "PluginDrainBudget.h"

using pluginevents::SleepDrainBudget;

TEST(PluginDrainBudget, StopsAfterAttemptCount) {
  SleepDrainBudget budget(2, 1000, 10000);
  EXPECT_TRUE(budget.beginAttempt(1000));
  EXPECT_TRUE(budget.beginAttempt(1500));
  EXPECT_FALSE(budget.available(1600));
  EXPECT_FALSE(budget.beginAttempt(1600));
}

TEST(PluginDrainBudget, StopsWhenWindowEnds) {
  SleepDrainBudget budget(4, 1000, 10000);
  EXPECT_EQ(budget.remainingTime(4000), 7000u);
  EXPECT_FALSE(budget.beginAttempt(11000));
  EXPECT_EQ(budget.remainingTime(11000), 0u);
}

TEST(PluginDrainBudget, SurvivesMillisWrap) {
  SleepDrainBudget budget(4, 0xFFFFF000u, 10000);
  EXPECT_TRUE(budget.available(0x00000100u));  // 0x1100 ms elapsed across the wrap
  EXPECT_EQ(budget.remainingTime(0x00000100u), 10000u - 0x1100u);
}
