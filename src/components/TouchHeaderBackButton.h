#pragma once

#include <FreeInkUIGfxRenderer.h>

#include "GfxRenderer.h"
#include "MappedInputManager.h"
#include "themes/BaseTheme.h"

namespace TouchHeaderBackButton {

constexpr int ICON_SIZE = 32;
// Keep navigation controls close to the divider while leaving the status row unchanged.
constexpr int TITLE_VERTICAL_OFFSET = 11;

struct Layout {
  Rect iconRect;
  Rect touchRect;
  int titleX;
};

Layout layout(const Rect& header);
int height(const ThemeMetrics& metrics, const MappedInputManager& input);
Rect headerRect(const GfxRenderer& renderer, const MappedInputManager& input);
Rect headerRect(const GfxRenderer& renderer, const MappedInputManager& input, const Rect& area);
Rect standardHeaderRect(const GfxRenderer& renderer);
Rect compactHeaderRect(const GfxRenderer& renderer);
int contentTop(const GfxRenderer& renderer, const MappedInputManager& input, int areaTop = 0);
bool wasTapped(const MappedInputManager& input, const Rect& header);
bool wasTapped(const MappedInputManager& input, const GfxRenderer& renderer);
// Also takes the title beside the arrow: the left half of the header, so no text is measured.
bool wasTitleTapped(const MappedInputManager& input, const GfxRenderer& renderer);
// Without touch hardware these draw the plain header (GUI.drawHeader /
// CompactHeader::drawTitle) instead, so callers need no touch check.
// showBack=false keeps the title where it would be but hides the back icon,
// for states that cannot be left (e.g. while installing).
void draw(GfxRenderer& renderer, const Rect& header, const char* title, bool readerContext, int rightReserve = 0,
          const char* subtitle = nullptr, int verticalOffset = TITLE_VERTICAL_OFFSET, bool showStatus = true,
          bool showBack = true);
void draw(const GfxRenderer& renderer, freeink::ui::GfxRendererTarget& target, const Rect& header, const char* title,
          bool readerContext, int rightReserve = 0, const char* subtitle = nullptr,
          int verticalOffset = TITLE_VERTICAL_OFFSET, bool showStatus = true, bool showBack = true);
void drawCompact(GfxRenderer& renderer, const char* title, bool readerContext = false, bool showDate = false,
                 int verticalOffset = TITLE_VERTICAL_OFFSET);

}  // namespace TouchHeaderBackButton
