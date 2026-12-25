#pragma once

#include <cstdint>
#include <initializer_list>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "util/QuickLockTrigger.h"

// A reader owns one tracker for each logical side button and for front
// Left/Right. Short actions fire on release; long actions fire once when the
// hold threshold is reached. A button with no long action fires its short
// action on the press instead, unless Power or the other button of its pair is
// down or the Up+Down chord is set (a chord may be forming).
// A side button with a double-press action holds its short action back for
// sideButtonDoublePressMs after the release; a second press inside that window
// fires the double action on the press, under the same chord rule.
// Tracking only starts on a press edge, so a button already held while a
// reader activity opens cannot turn into an accidental shortcut.
class ReaderButtonShortcuts {
 public:
  struct Result {
    bool consumed = false;
    bool triggered = false;
    bool longPress = false;
    bool doublePress = false;
    bool up = false;
    bool front = false;
    uint8_t action = CrossPointSettings::IGNORE;
  };

  static QuickLockTrigger quickLockTrigger(const Result& result) {
    if (result.front) return result.up ? QuickLockTrigger::FrontLeftLong : QuickLockTrigger::FrontRightLong;
    if (result.doublePress) return result.up ? QuickLockTrigger::SideUpDouble : QuickLockTrigger::SideDownDouble;
    if (result.up) return result.longPress ? QuickLockTrigger::SideUpLong : QuickLockTrigger::SideUpShort;
    return result.longPress ? QuickLockTrigger::SideDownLong : QuickLockTrigger::SideDownShort;
  }

  static bool shouldConsume(const Result& result, const MappedInputManager& input) {
    // Chord Page Turn arrives as an injected front-button release while a side
    // button may still be held. Let that release reach the reader page handler.
    return result.consumed && !hasInjectedPageTurn(input);
  }

  // A single press is waiting for its double-press window to end.
  bool pending() const { return up_.tapPending || down_.tapPending; }

  Result update(const MappedInputManager& input, unsigned long now) {
    // Input replayed after a stall can carry a sample time just before the last pass.
    if (lastUpdate_ - now < STALE_TAP_MS) now = lastUpdate_;
    // Another screen, a chord or Quick Lock took over after the first press.
    if (now - lastUpdate_ >= STALE_TAP_MS) up_.tapPending = down_.tapPending = false;
    lastUpdate_ = now;

    const unsigned long sideHoldMs = ReaderUtils::sideHoldMs();
    const bool sideChord = SETTINGS.sideButtonChordAction != CrossPointSettings::CHORD_DISABLED;
    Result upResult = updateOne(input, MappedInputManager::Button::Up, true, up_, now, SETTINGS.sideButtonUpShort,
                                input.readerNavigationLongAction(MappedInputManager::Button::Up),
                                input.readerSideDoubleAction(MappedInputManager::Button::Up), sideHoldMs, sideChord);
    Result downResult =
        updateOne(input, MappedInputManager::Button::Down, false, down_, now, SETTINGS.sideButtonDownShort,
                  input.readerNavigationLongAction(MappedInputManager::Button::Down),
                  input.readerSideDoubleAction(MappedInputManager::Button::Down), sideHoldMs, sideChord);
    Result leftResult =
        updateOne(input, MappedInputManager::Button::Left, true, left_, now, CrossPointSettings::PREVIOUS_PAGE,
                  input.readerNavigationLongAction(MappedInputManager::Button::Left), CrossPointSettings::IGNORE,
                  ReaderUtils::SKIP_HOLD_MS, false);
    Result rightResult =
        updateOne(input, MappedInputManager::Button::Right, false, right_, now, CrossPointSettings::PAGE_TURN,
                  input.readerNavigationLongAction(MappedInputManager::Button::Right), CrossPointSettings::IGNORE,
                  ReaderUtils::SKIP_HOLD_MS, false);
    leftResult.front = rightResult.front = true;
    if (leftResult.triggered) return leftResult;
    if (rightResult.triggered) return rightResult;
    if (upResult.triggered) return upResult;
    if (downResult.triggered) return downResult;
    // The end of the window has no input of its own: leave a pass that carries
    // some to its handler and fire on the next one.
    if (pending() && !input.wasAnyPressed() && !input.wasAnyReleased() && !input.wasScreenTouchReleased() &&
        !hasInjectedPageTurn(input)) {
      for (ButtonState* const state : {&up_, &down_}) {
        if (!state->tapPending || now - state->tapAt < SETTINGS.sideButtonDoublePressMs) continue;
        state->tapPending = false;
        Result single;
        single.consumed = true;
        single.triggered = true;
        single.up = state == &up_;
        single.action = state->tapAction;
        return single;
      }
    }
    upResult.consumed = upResult.consumed || downResult.consumed || leftResult.consumed || rightResult.consumed;
    return upResult;
  }

 private:
  static constexpr unsigned long STALE_TAP_MS = 2000;

  struct ButtonState {
    unsigned long pressedAt = 0;
    unsigned long tapAt = 0;
    bool tracking = false;
    bool longFired = false;
    bool pressFired = false;
    bool second = false;
    bool tapPending = false;
    uint8_t tapAction = CrossPointSettings::IGNORE;
  };
  ButtonState up_;
  ButtonState down_;
  ButtonState left_;
  ButtonState right_;
  unsigned long lastUpdate_ = 0;

  static bool hasInjectedPageTurn(const MappedInputManager& input) {
    return input.hasInjectedRelease(MappedInputManager::Button::Right) ||
           input.hasInjectedRelease(MappedInputManager::Button::Left);
  }

  static MappedInputManager::Button pairedButton(const MappedInputManager::Button button) {
    switch (button) {
      case MappedInputManager::Button::Up:
        return MappedInputManager::Button::Down;
      case MappedInputManager::Button::Down:
        return MappedInputManager::Button::Up;
      case MappedInputManager::Button::Left:
        return MappedInputManager::Button::Right;
      default:
        return MappedInputManager::Button::Left;
    }
  }

  static Result updateOne(const MappedInputManager& input, const MappedInputManager::Button button, const bool up,
                          ButtonState& state, const unsigned long now, const uint8_t originalShortAction,
                          const uint8_t longAction, const uint8_t doubleAction, const unsigned long holdMs,
                          const bool chordConfigured) {
    Result result;
    result.up = up;
    if (input.wasPressed(button)) {
      state.pressedAt = now;
      state.tracking = true;
      state.longFired = false;
      const bool expired = state.tapPending && now - state.tapAt >= SETTINGS.sideButtonDoublePressMs;
      state.second = state.tapPending && !expired && doubleAction != CrossPointSettings::IGNORE;
      state.tapPending = false;
      state.pressFired =
          (state.second || (longAction == CrossPointSettings::IGNORE && doubleAction == CrossPointSettings::IGNORE)) &&
          !chordConfigured && !input.isPressed(MappedInputManager::Button::Power) &&
          !input.isPressed(pairedButton(button));
      if (state.pressFired || expired) {
        result.consumed = true;
        result.triggered = true;
        result.doublePress = state.second;
        result.action = state.second ? doubleAction
                        : expired    ? state.tapAction
                                     : input.readerPageTurnAction(button, originalShortAction);
        if (!input.isPressed(button)) state.tracking = false;
        return result;
      }
    }
    if (!state.tracking) return result;

    result.consumed = true;
    const bool pressed = input.isPressed(button);
    const bool released = input.wasReleased(button);
    if (!state.longFired && !state.pressFired && longAction != CrossPointSettings::IGNORE &&
        now - state.pressedAt >= holdMs && (pressed || released)) {
      state.longFired = true;
      result.triggered = true;
      result.longPress = true;
      result.action = longAction;
    } else if (released && !state.longFired && !state.pressFired) {
      const uint8_t shortAction = input.readerPageTurnAction(button, originalShortAction);
      if (doubleAction != CrossPointSettings::IGNORE && !state.second) {
        state.tapPending = true;
        state.tapAt = now;
        state.tapAction = shortAction;
      } else {
        result.triggered = true;
        result.doublePress = state.second;
        result.action = state.second ? doubleAction : shortAction;
      }
    }
    if (!pressed) state.tracking = false;
    return result;
  }
};
