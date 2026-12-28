#pragma once
#include "activities/Activity.h"

class BootActivity final : public Activity {
  const bool bookFollows;

 public:
  explicit BootActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const bool bookFollows)
      : Activity("Boot", renderer, mappedInput), bookFollows(bookFollows) {}
  void onEnter() override;
  bool isUsableBootScreen() const override { return false; }
};
