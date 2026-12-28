#pragma once

#include <FreeInkApp.h>

#include <algorithm>

namespace ReaderSliderSteps {
namespace fui = freeink::ui;

constexpr int MIN_WIDTH = 56;
constexpr int EXTRA_WIDTH = 12;

// Reserve the track before widening the ends, including with long inline labels.
inline int16_t width(const fui::ThemeTokens& theme, const int bandWidth, const int preferred) {
  const int available = (bandWidth - theme.minTouchSize) / 2 - theme.spaceSm;
  return static_cast<int16_t>(std::max(0, std::min(available, std::max(preferred + EXTRA_WIDTH, MIN_WIDTH))));
}

// The - and + at the ends of a slider's band. Each tap area fills its end of the row.
template <size_t N>
void draw(fui::Screen<N>& screen, const fui::Rect& row, const fui::Rect& band, const int16_t stepWidth,
          const fui::ActionId decrement, const fui::ActionId increment, const bool enabled = true) {
  fui::ButtonProps step;
  step.text = screen.theme().bodyText;
  step.text.bold = true;
  step.styles = fui::plainStyles();
  step.inputMask = fui::InputTouch;
  step.enabled = enabled;
  // The padding below covers the end labels and the gap up to the track. Automatic
  // square expansion could spill into the next row or the header.
  step.minTouchSize = 0;
  step.hitPadding.top = static_cast<int16_t>(band.y - row.y);
  step.hitPadding.bottom = static_cast<int16_t>(row.bottom() - band.bottom());
  const auto safe = screen.frame().safeRect();
  // An inline label occupies the start of the row up to the spaceMd gap.
  step.hitPadding.left = band.x > row.x ? screen.theme().spaceMd : static_cast<int16_t>(row.x - safe.x);
  step.hitPadding.right = screen.theme().spaceSm;
  step.label = "-";
  step.action = decrement;
  step.value = -1;
  fui::button(screen.frame(), fui::Rect{band.x, band.y, stepWidth, band.height}, step);

  step.hitPadding.left = screen.theme().spaceSm;
  step.hitPadding.right = static_cast<int16_t>(safe.right() - band.right());
  step.label = "+";
  step.action = increment;
  step.value = 1;
  fui::button(screen.frame(), fui::Rect{static_cast<int16_t>(band.right() - stepWidth), band.y, stepWidth, band.height},
              step);
}
}  // namespace ReaderSliderSteps
