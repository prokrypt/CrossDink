#include "UIThemeTokens.h"

namespace {
int16_t scaledListMetric(const int metric) {
  constexpr int baseFontSize = 10;
  int scaleFontSize = baseFontSize;
  switch (SETTINGS.uiScale) {
    case CrossPointSettings::UI_SCALE_LARGE:
      scaleFontSize = 12;
      break;
    case CrossPointSettings::UI_SCALE_SMALL:
    default:
      break;
  }
  return static_cast<int16_t>((metric * scaleFontSize + baseFontSize / 2) / baseFontSize);
}
}  // namespace

freeink::ui::ListProps makeUiListProps() { return freeink::ui::ListProps{}; }

int16_t uiListRowHeight(const freeink::ui::ThemeTokens& tokens, const UiListRowType rowType) {
  if (gpio.hasTouch()) return tokens.rowHeight;

  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  switch (rowType) {
    case UiListRowType::SingleLine:
      return scaledListMetric(metrics.listRowHeight);
    case UiListRowType::WithSubtitle:
      return scaledListMetric(metrics.listWithSubtitleRowHeight);
  }
  return tokens.rowHeight;
}

uint16_t configureUiList(freeink::ui::ListProps& props, const freeink::ui::ThemeTokens& tokens,
                         const freeink::ui::Rect rect, const UiListRowType rowType) {
  // Button-only menus used compact, single-line rows before their FreeInkUI
  // migration. Keep that layout unless the caller explicitly needs a subtitle.
#if CROSSDINK_APP_CAP_TOUCH
  if (!gpio.hasTouch() && rowType == UiListRowType::SingleLine) props.labelText.maxLines = 1;
#else
  if (rowType == UiListRowType::SingleLine) props.labelText.maxLines = 1;
#endif
  if (props.rowHeight <= 0) props.rowHeight = uiListRowHeight(tokens, rowType);
  // Subtitle rows may wrap their labels, so retain FreeInkUI's font-derived
  // two-line height and avoid overlapping the following item.
  if (props.labelText.maxLines > 1) props.rowHeight = std::max(props.rowHeight, tokens.rowHeight);
  if (props.rowGap < 0) props.rowGap = tokens.listRowGap;
  props.hideSelection = !ListSelection::shown();
  return freeink::ui::listVisibleRows(rect, props.rowHeight, props.rowGap);
}

void configureUiListSectionHeaders(freeink::ui::ListProps& props, const freeink::ui::ThemeTokens& tokens) {
  if (SETTINGS.uiTheme != CrossPointSettings::UI_THEME::ROUNDEDRAFF) return;

  props.headerText = tokens.titleText;
  props.headerText.bold = true;
  props.sectionGap = halTiltSensor.isAvailable() ? 10 : 20;
}
