#pragma once

// X4 Pro: one byte in the clock chip, which keeps running through a cut of the
// main supply, says how far a sleep or wake got. The boot after a power-on reset
// logs it, so a power loss can be told apart:
//   asleep     in deep sleep, or at the wake before setup() ran
//   waking     between the start of setup() and its end
//   awake      after setup(), in use
//   power-off  Goodies > Power Off
//   none       never written (first boot with this code, or the clock lost power)
//   unread     the clock did not answer
// Never blocks: a busy or failing bus skips the access (10 ms at worst).
namespace SleepMarker {

#if FREEINK_DEVICE_X4PRO && !defined(SIMULATOR)
// First in setup(), before the power latch is touched.
void wakeStarted();
// setup() is over.
void bootDone();
// Last I2C use before deep sleep, while the touch rail on the same bus is still up.
void sleeping(bool powerOff);
// After a power-on reset " marker=asleep power=held", else "". A failed read is retried by the next call.
const char* bootDetail();
// Result and time of wakeStarted()'s write, for the boot log.
const char* wakeWrite();
#else
inline void wakeStarted() {}
inline void bootDone() {}
inline void sleeping(bool) {}
inline const char* bootDetail() { return ""; }
inline const char* wakeWrite() { return ""; }
#endif

}  // namespace SleepMarker
