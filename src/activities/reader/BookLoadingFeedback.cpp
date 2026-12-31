#include "BookLoadingFeedback.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include "components/UITheme.h"

bool BookLoadingFeedback::showIfDue(GfxRenderer& renderer) {
  if (!renderer.hasFrameBuffer() || !isDue(millis())) return false;
  finish();
  shown = true;
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  return true;
}

void BookLoadingFeedback::showIndexing(GfxRenderer& renderer) {
  const auto orientation = static_cast<int8_t>(renderer.getOrientation());
  if (indexingOrientation == orientation) return;
  const bool replaceLoading = shown;
  finish();
  if (!renderer.hasFrameBuffer()) return;
  if (replaceLoading) renderer.clearScreen();
  UITheme::drawDeferredPopup(renderer, tr(STR_INDEXING));
  indexingOrientation = orientation;
}
