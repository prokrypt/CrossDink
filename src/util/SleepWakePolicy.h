#pragma once

#include <cstddef>
#include <cstdint>

namespace SleepWakePolicy {

enum class Resume : uint8_t {
  Splash,
  Silent,
  Network,
  SplashlessWake,
};

constexpr bool hasValidSavedFrame(const bool exists, const size_t actualSize, const size_t expectedSize) {
  return exists && actualSize == expectedSize;
}

// A UC8279 X3 can skip its initial resync only after a saved Quick Resume frame
// has been verified. Other resume paths retain their existing behavior.
constexpr bool shouldInitializeSeamlessly(const Resume resume, const bool isUc8279X3, const bool hasValidFrame) {
  return resume != Resume::Splash && !(resume == Resume::SplashlessWake && isUc8279X3 && !hasValidFrame);
}

// Power while the device works behind the sleep screen: the rule of a deep-sleep
// wake (any press, or the long hold). The press that put it to sleep, still held
// when the work starts, does not count: heldAtStart is the button at the sleep
// entry's last key check, so a press begun after that does.
class PowerWakeWatch {
 public:
  constexpr explicit PowerWakeWatch(const bool heldAtStart) : released(!heldAtStart) {}

  constexpr bool wakes(const bool pressed, const unsigned long heldMs, const bool shortPressWakes,
                       const unsigned long longPressMs) {
    if (!pressed) {
      released = true;
      return false;
    }
    return released && (shortPressWakes || heldMs >= longPressMs);
  }

 private:
  bool released;
};

}  // namespace SleepWakePolicy
