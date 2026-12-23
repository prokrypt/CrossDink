#pragma once

#include <chrono>
#include <cstdint>

#include "FrontlightSchedule.h"

// Dark Mode on/off times, in local minutes since midnight. Pure, for host tests.
namespace DarkModeSchedule {
constexpr uint16_t kDefaultOnAt = 22 * 60;
constexpr uint16_t kDefaultOffAt = 7 * 60;

// Local wall-clock minutes since 1970-01-01 00:00 local time. Local, so a
// daylight-saving shift does not turn the last switch into a new one.
constexpr uint32_t localMinute(const uint16_t utcYear, const uint8_t utcMonth, const uint8_t utcDay,
                               const uint8_t utcHour, const uint8_t utcMinute, const uint8_t offsetQ) {
  const std::chrono::sys_days date{std::chrono::year{utcYear} / utcMonth / utcDay};
  const int32_t utc = static_cast<int32_t>(date.time_since_epoch().count()) * 1440 + utcHour * 60 + utcMinute;
  return static_cast<uint32_t>(utc + (static_cast<int32_t>(offsetQ) - 48) * 15);
}

// Identifies the latest switch at or before `now`: its local minute times two,
// plus one when it turns Dark Mode on. 0 when the times make no window.
constexpr uint32_t latestSwitch(const uint32_t now, const uint16_t onAt, const uint16_t offAt) {
  if (!FrontlightSchedule::hasCompleteWindow(true, onAt, offAt)) return 0;
  constexpr uint32_t day = FrontlightSchedule::kMinutesPerDay;
  const uint32_t sinceOn = (now + day - onAt) % day;
  const uint32_t sinceOff = (now + day - offAt) % day;
  return sinceOn < sinceOff ? (now - sinceOn) * 2 + 1 : (now - sinceOff) * 2;
}

// The clock went back across the last switch, at most the hour that repeats when
// daylight saving ends: that switch still counts and is not undone until its time comes again.
constexpr bool inRepeatedHour(const uint32_t now, const uint32_t lastSwitch) {
  return lastSwitch / 2 > now && lastSwitch / 2 - now <= 60;
}

constexpr bool turnsOn(const uint32_t switchId) { return (switchId & 1) != 0; }
}  // namespace DarkModeSchedule
