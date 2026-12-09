#pragma once

// Kept free of I18n.h: ActivityResult.h reaches this through FrontlightPanelModel.h in host tests.
struct ReaderTimeLeftLabels {
  char book[24]{};
  char chapter[24]{};

  bool empty() const { return !book[0] && !chapter[0]; }
};
