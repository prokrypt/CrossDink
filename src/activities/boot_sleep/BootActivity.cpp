#include "BootActivity.h"

#include <Bitmap.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "AppVersion.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ImageFolderIndex.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "images/Logo120.h"
#include "util/FrameCache.h"

namespace {

// A malformed/hostile BMP header can otherwise report implausible
// dimensions; this is well beyond any real panel and only guards the draw
// math below, not a supported image size.
constexpr int MAX_BOOT_IMAGE_DIMENSION = 4000;

bool isBootImagePath(const std::string& path) { return FsHelpers::hasBmpExtension(path); }

// Set when a custom image was decoded; onEnter() caches the finished frame
// after it is on the glass, so the next boot reads 48 KB instead of decoding.
std::string pendingBootCachePath;

// Letterboxed/centered draw matching BmpViewerActivity's simple centering
// (no crop or invert options — boot has no settings surface of its own).
bool drawCenteredBootBitmap(const GfxRenderer& renderer, Bitmap& bitmap) {
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  int x, y;

  // Match fitted sleep images: average source pixels before dithering on the
  // screen-sized grid so thin details are not skipped during reduction.
  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    const float scale = std::min(static_cast<float>(pageWidth) / bitmap.getWidth(),
                                 static_cast<float>(pageHeight) / bitmap.getHeight());
    const int targetWidth = static_cast<int>(std::floor((bitmap.getWidth() - 1) * scale)) + 1;
    const int targetHeight = static_cast<int>(std::floor((bitmap.getHeight() - 1) * scale)) + 1;
    bitmap.setDitheredOutputSize(targetWidth, targetHeight);
  }

  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    const float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);
    if (ratio > screenRatio) {
      x = 0;
      y = static_cast<int>(std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2));
    } else {
      x = static_cast<int>(std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2));
      y = 0;
    }
  } else {
    x = (pageWidth - bitmap.getWidth()) / 2;
    y = (pageHeight - bitmap.getHeight()) / 2;
  }

  renderer.clearScreen();
  return renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, 0, 0);
}

bool tryDrawCustomBootImage(const GfxRenderer& renderer, const std::string& path) {
  FsFile file;
  if (!Storage.openFileForRead("BOOT", path, file)) {
    LOG_ERR("BOOT", "Failed to open custom boot image: %s", path.c_str());
    return false;
  }

  char variant[48];
  snprintf(variant, sizeof(variant), "boot|%d|%d|%d", static_cast<int>(renderer.getOrientation()),
           renderer.getScreenWidth(), renderer.getScreenHeight());
  const std::string cachePath = frameCachePath(path, file, variant);
  uint8_t* const frame[] = {renderer.getFrameBuffer()};
  if (readFrameCache(cachePath, frame, 1, renderer.getBufferSize())) {
    LOG_INF("BOOT", "Boot image cache hit");
    file.close();
    return true;
  }

  Bitmap bitmap(file, true);
  const BmpReaderError parseResult = bitmap.parseHeaders();
  if (parseResult != BmpReaderError::Ok) {
    LOG_ERR("BOOT", "Failed to parse custom boot BMP %s: %s", path.c_str(), Bitmap::errorToString(parseResult));
    file.close();
    return false;
  }
  if (bitmap.getWidth() <= 0 || bitmap.getHeight() <= 0 || bitmap.getWidth() > MAX_BOOT_IMAGE_DIMENSION ||
      bitmap.getHeight() > MAX_BOOT_IMAGE_DIMENSION) {
    LOG_ERR("BOOT", "Custom boot BMP %s has implausible dimensions %dx%d", path.c_str(), bitmap.getWidth(),
            bitmap.getHeight());
    file.close();
    return false;
  }

  // Clears any partial cache read; a failed decode still shows, uncached.
  if (drawCenteredBootBitmap(renderer, bitmap)) pendingBootCachePath = cachePath;
  file.close();
  return true;
}

bool tryDrawPinnedBootImage(const GfxRenderer& renderer) {
  const std::string& favorite = APP_STATE.favoriteBootImagePath;
  if (favorite.empty() || !isBootImagePath(favorite) || !Storage.exists(favorite.c_str())) return false;

  LOG_INF("BOOT", "Loading pinned boot image: %s", favorite.c_str());
  return tryDrawCustomBootImage(renderer, favorite);
}

bool tryDrawRotatingBootImage(const GfxRenderer& renderer) {
  std::string bootDir;
  if (!ImageFolderIndex::resolveBootScreenDirectory(bootDir)) return false;

  const auto pickAndDraw = [&](const bool validateBmpHeaders) {
    ImageFolderIndex::Selection selection;
    if (!ImageFolderIndex::select(bootDir, false, validateBmpHeaders, APP_STATE.recentBootImages,
                                  CrossPointState::BOOT_RECENT_COUNT, APP_STATE.recentBootPos, APP_STATE.recentBootFill,
                                  std::min(APP_STATE.recentBootFill, CrossPointState::BOOT_RECENT_COUNT), selection)) {
      return false;
    }
    if (!tryDrawCustomBootImage(renderer, selection.path)) return false;

    APP_STATE.pushRecentBoot(selection.index);
    APP_STATE.saveToFile();
    return true;
  };

  if (pickAndDraw(false)) return true;

  // A corrupt BMP shouldn't strand an otherwise valid folder on the fallback
  // logo forever; re-scan with header validation once, same recovery sleep
  // screens use for their own folder.
  return pickAndDraw(true);
}

void drawDefaultBootLogo(const GfxRenderer& renderer) {
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSDINK), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_BOOTING));
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer);
  GUI.drawHelpText(renderer, Rect{safe.x, safe.y + safe.height - 30, safe.width, 30}, AppVersion::version());
}

}  // namespace

void BootActivity::onEnter() {
  Activity::onEnter();

  const bool customImage =
      SETTINGS.customBootscreenEnabled && (tryDrawPinnedBootImage(renderer) || tryDrawRotatingBootImage(renderer));
  if (!customImage) drawDefaultBootLogo(renderer);

  {
    // RenderLock: setup()'s early PON may still be running on the render task.
    RenderLock lock;
    // The last book loads under the logo's waveform; its first page finishes this
    // refresh. A custom image keeps the glass until the book is loaded.
    renderer.setDeferFastRefresh(bookFollows && !customImage);
    renderer.displayBuffer();
    renderer.setDeferFastRefresh(false);
  }
  if (!pendingBootCachePath.empty()) {
    const uint8_t* const frame[] = {renderer.getFrameBuffer()};
    writeFrameCache(pendingBootCachePath, frame, 1, renderer.getBufferSize());
    pendingBootCachePath.clear();
  }
}
