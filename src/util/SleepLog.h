#pragma once

#include <PsramLog.h>

// Deep sleep wipes the PSRAM log ring. With System > Files > "Save Debug Log
// Before Sleep" on (off by default) every deep sleep first appends the ring to
// /crossdink-debug.log; at 1 MB that file becomes crossdink-debug.old.log.
//
// Debug builds: also, the first deep sleep of each build copies the whole PSRAM log
// to /debug/sleep-<sha8>.log (deep sleep wipes the ring; the wake's own lines
// are already in the normal log). An existing file means this build already
// logged a sleep, so nothing is written.
//
// Goodies > Sleep-reboot-log (after a confirm) runs the same sleep path but
// restarts at the end instead of powering down. A restart keeps the ring, so
// the log is read afterwards from /api/psram-log; nothing is written to SD.
namespace SleepLog {
#if CROSSDINK_HAS_PSRAM_LOG_RING
// Just before Storage.shutdown() in enterDeepSleep(). With the setting off:
// nothing in release builds; one SD stat in debug builds, plus one write of
// the whole ring (up to 512 KB) the first time per build. Nothing when a
// sleep-reboot is armed.
void onSleep();
#else
inline void onSleep() {}
#endif

#if CROSSDINK_PSRAM_LOG && !defined(SIMULATOR)
// Goodies, SLEEPREBOOT or a running macro: the next enterDeepSleep() restarts
// instead of sleeping.
void armSleepReboot();
// Last step of enterDeepSleep(), in place of the power-down: restarts when a
// sleep-reboot is armed (does not return), else returns.
void restartIfArmed();
#else
inline void armSleepReboot() {}
inline void restartIfArmed() {}
#endif
}  // namespace SleepLog
