#include <gtest/gtest.h>

#include "DarkModeSchedule.h"

namespace {
using DarkModeSchedule::latestSwitch;
using DarkModeSchedule::localMinute;
using DarkModeSchedule::turnsOn;

constexpr uint8_t kUtc = 48;
constexpr uint16_t kOn = DarkModeSchedule::kDefaultOnAt;
constexpr uint16_t kOff = DarkModeSchedule::kDefaultOffAt;

constexpr uint32_t at(const uint8_t day, const uint8_t hour, const uint8_t minute = 0) {
  return localMinute(2026, 12, day, hour, minute, kUtc);
}

TEST(DarkModeSchedule, OvernightWindowSwitchesAtItsTimes) {
  const uint32_t night = latestSwitch(at(1, 23), kOn, kOff);
  EXPECT_TRUE(turnsOn(night));
  EXPECT_EQ(latestSwitch(at(2, 6, 59), kOn, kOff), night);
  const uint32_t day = latestSwitch(at(2, 7), kOn, kOff);
  EXPECT_FALSE(turnsOn(day));
  EXPECT_NE(day, 0u);
  EXPECT_EQ(latestSwitch(at(2, 21, 59), kOn, kOff), day);
  const uint32_t nextNight = latestSwitch(at(2, 22), kOn, kOff);
  EXPECT_TRUE(turnsOn(nextNight));
  EXPECT_NE(nextNight, night);
}

TEST(DarkModeSchedule, DaytimeWindow) {
  EXPECT_FALSE(turnsOn(latestSwitch(at(1, 8, 59), 9 * 60, 17 * 60)));
  EXPECT_TRUE(turnsOn(latestSwitch(at(1, 9), 9 * 60, 17 * 60)));
  EXPECT_FALSE(turnsOn(latestSwitch(at(1, 17), 9 * 60, 17 * 60)));
}

TEST(DarkModeSchedule, LocalMinuteAppliesTheOffsetAcrossMidnight) {
  EXPECT_EQ(localMinute(1970, 1, 2, 0, 5, kUtc), 1445u);
  // UTC-8 on New Year's Day is still the evening before.
  EXPECT_EQ(localMinute(2027, 1, 1, 3, 30, kUtc - 32), localMinute(2026, 12, 31, 19, 30, kUtc));
  EXPECT_EQ(localMinute(2026, 12, 1, 20, 0, kUtc + 23), localMinute(2026, 12, 2, 1, 45, kUtc));
}

TEST(DarkModeSchedule, DaylightSavingShiftIsNotANewSwitch) {
  EXPECT_EQ(latestSwitch(localMinute(2026, 11, 1, 8, 59, kUtc - 28), kOn, kOff),
            latestSwitch(localMinute(2026, 11, 1, 9, 0, kUtc - 32), kOn, kOff));
}

TEST(DarkModeSchedule, RepeatedHourKeepsTheSwitchInIt) {
  using DarkModeSchedule::inRepeatedHour;
  constexpr uint16_t onAt = 90;  // 1:30, twice on 1 November 2026 in New York
  const auto newYork = [](const uint8_t utcHour, const uint8_t minute, const int offsetHours) {
    return localMinute(2026, 11, 1, utcHour, minute, static_cast<uint8_t>(kUtc + offsetHours * 4));
  };
  const uint32_t on = latestSwitch(newYork(5, 30, -4), onAt, kOff);
  ASSERT_TRUE(turnsOn(on));
  EXPECT_FALSE(inRepeatedHour(newYork(5, 59, -4), on));
  EXPECT_NE(latestSwitch(newYork(6, 0, -5), onAt, kOff), on);  // 1:00 again
  EXPECT_TRUE(inRepeatedHour(newYork(6, 0, -5), on));
  EXPECT_EQ(latestSwitch(newYork(6, 30, -5), onAt, kOff), on);
  // A clock that was hours ahead and got corrected follows the schedule.
  EXPECT_FALSE(inRepeatedHour(at(1, 12), latestSwitch(at(1, 22), kOn, kOff)));
}

TEST(DarkModeSchedule, NoWindowMeansNoSwitch) {
  EXPECT_EQ(latestSwitch(at(1, 12), kOn, kOn), 0u);
  EXPECT_EQ(latestSwitch(at(1, 12), FrontlightSchedule::kUnsetTimeOfDay, kOff), 0u);
}
}  // namespace
