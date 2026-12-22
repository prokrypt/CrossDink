#pragma once

inline constexpr int STR_STATS_LESS_THAN_MIN = 0;
inline constexpr int STR_STATS_MINUTE_SUFFIX = 1;
inline constexpr int STR_STATS_EST_WPM = 2;
inline constexpr int STR_STATS_PAGES_PER_MIN = 3;
inline const char* testStatsMinuteSuffix = "m";
inline const char* tr(int key) { return key == STR_STATS_MINUTE_SUFFIX ? testStatsMinuteSuffix : "< 1m"; }
