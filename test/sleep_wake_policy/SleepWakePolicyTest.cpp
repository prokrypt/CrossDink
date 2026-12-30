#include <gtest/gtest.h>

#include <cstring>

#include "SleepWakePolicy.h"
#include "UnfinishedBooks.h"

namespace {
constexpr size_t kExpectedFrameBytes = 52272;
}

TEST(SleepWakePolicy, Uc8279X3OrdinaryWakeWithoutFrameIsNotSeamless) {
  EXPECT_FALSE(SleepWakePolicy::shouldInitializeSeamlessly(SleepWakePolicy::Resume::SplashlessWake,
                                                           /*isUc8279X3=*/true, /*hasValidFrame=*/false));
}

TEST(SleepWakePolicy, Uc8279X3QuickResumeWithValidFrameIsSeamless) {
  const bool validFrame =
      SleepWakePolicy::hasValidSavedFrame(/*exists=*/true, kExpectedFrameBytes, kExpectedFrameBytes);
  EXPECT_TRUE(validFrame);
  EXPECT_TRUE(SleepWakePolicy::shouldInitializeSeamlessly(SleepWakePolicy::Resume::SplashlessWake,
                                                          /*isUc8279X3=*/true, validFrame));
}

TEST(SleepWakePolicy, ColdBootIsNotSeamless) {
  EXPECT_FALSE(SleepWakePolicy::shouldInitializeSeamlessly(SleepWakePolicy::Resume::Splash,
                                                           /*isUc8279X3=*/true, /*hasValidFrame=*/true));
}

TEST(SleepWakePolicy, SilentRestartRetainsExistingSeamlessBehavior) {
  EXPECT_TRUE(SleepWakePolicy::shouldInitializeSeamlessly(SleepWakePolicy::Resume::Silent,
                                                          /*isUc8279X3=*/true, /*hasValidFrame=*/false));
}

TEST(SleepWakePolicy, OtherProfilesRetainExistingSplashlessBehavior) {
  EXPECT_TRUE(SleepWakePolicy::shouldInitializeSeamlessly(SleepWakePolicy::Resume::SplashlessWake,
                                                          /*isUc8279X3=*/false, /*hasValidFrame=*/false));
}

TEST(SleepWakePolicy, MissingOrWrongSizedFrameIsInvalid) {
  EXPECT_FALSE(SleepWakePolicy::hasValidSavedFrame(/*exists=*/false, kExpectedFrameBytes, kExpectedFrameBytes));
  EXPECT_FALSE(SleepWakePolicy::hasValidSavedFrame(/*exists=*/true, kExpectedFrameBytes - 1, kExpectedFrameBytes));
  EXPECT_FALSE(SleepWakePolicy::hasValidSavedFrame(/*exists=*/true, kExpectedFrameBytes + 1, kExpectedFrameBytes));
}

TEST(PowerWakeWatch, PressThatPutTheDeviceToSleepDoesNotWake) {
  SleepWakePolicy::PowerWakeWatch watch(/*heldAtStart=*/true);
  EXPECT_FALSE(watch.wakes(/*pressed=*/true, /*heldMs=*/900, /*shortPressWakes=*/true, /*longPressMs=*/400));
  EXPECT_FALSE(watch.wakes(false, 0, true, 400));
  EXPECT_TRUE(watch.wakes(true, 1, true, 400));
}

TEST(PowerWakeWatch, ShortPressWakesOnlyWhenTheSettingSaysSo) {
  SleepWakePolicy::PowerWakeWatch watch(/*heldAtStart=*/false);
  EXPECT_FALSE(watch.wakes(false, 0, false, 400));
  EXPECT_FALSE(watch.wakes(true, 399, false, 400));
  EXPECT_TRUE(watch.wakes(true, 400, false, 400));
}

TEST(PowerWakeWatch, PressBegunBeforeTheFirstSampleWakes) {
  SleepWakePolicy::PowerWakeWatch watch(/*heldAtStart=*/false);
  EXPECT_TRUE(watch.wakes(true, 400, false, 400));
}

TEST(UnfinishedBooks, PassesOverABookThatNeverFinished) {
  UnfinishedBooks books;
  memset(&books, 0xA5, sizeof(books));  // power-on garbage
  books.begin(1);
  EXPECT_TRUE(books.start(7));
  books.finish();
  EXPECT_TRUE(books.start(8));
  books.begin(1);  // reset while preparing 8
  EXPECT_FALSE(books.start(8));
  EXPECT_TRUE(books.start(7));
  books.finish();
  books.begin(1);
  EXPECT_FALSE(books.start(8));
}

TEST(UnfinishedBooks, AnotherFirmwareBuildTriesEveryBookAgain) {
  UnfinishedBooks books{};
  books.begin(1);
  EXPECT_TRUE(books.start(8));
  books.begin(1);
  EXPECT_FALSE(books.start(8));
  books.begin(2);
  EXPECT_TRUE(books.start(8));
}

TEST(UnfinishedBooks, ForgetsTheOldest) {
  UnfinishedBooks books{};
  books.begin(1);
  for (uint32_t book = 1; book <= std::size(books.skipped) + 1; ++book) {
    EXPECT_TRUE(books.start(book));
    books.begin(1);
  }
  EXPECT_FALSE(books.start(2));
  EXPECT_TRUE(books.start(1));
}
