#include "SleepActivity.h"

#include <BitmapHelpers.h>
#include <BmpToBmpConverter.h>
#include <BoardConfig.h>
#include <Epub.h>
#ifndef SIMULATOR
#include <FreeInkDisplay.h>
#endif
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <GifImageLayout.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <PngRowDecoder.h>
#include <Xtc.h>
#include <ZipFile.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>

#include "../home/RecentBookProgress.h"
#include "../reader/BookStatsTracking.h"
#include "../reader/BookStatsView.h"
#include "../reader/EpubReaderActivity.h"
#include "../reader/EpubReaderUtils.h"
#include "../reader/TxtReaderActivity.h"
#include "../reader/XtcReaderActivity.h"
#include "AppCapabilities.h"
#include "AppVersion.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "Epub/converters/DirectPixelWriter.h"
#include "ImageFolderIndex.h"
#include "RecentBooksStore.h"
#include "SleepCoverAssets.h"
#include "activities/reader/ReaderUtils.h"
#include "components/UITheme.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"
#include "images/Logo120.h"
#include "images/MoonIcon.h"
#include "util/BmpLevelDecode.h"
#include "util/FrameCache.h"
#include "util/WorkerTask.h"

namespace {

constexpr bool TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH = true;
constexpr int sleepBuildInfoSideMargin = 20;

// The final B/W sleep frame: its waveform runs while enterDeepSleep() writes
// what is held and the outgoing screens exit, and display.deepSleep() waits it
// out before powering the panel off. Same Half waveform as the blocking path,
// which panels without a deferred refresh (and the fading fix) still take.
void refreshSleepFrame(const GfxRenderer& renderer) {
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayBufferAsync(HalDisplay::HALF_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  }
}

// The final gray sleep frame, the same way: the Direct gray waveform runs
// while enterDeepSleep() writes, and display.deepSleep() powers the panel off.
void refreshSleepGrayFrame(const GfxRenderer& renderer) {
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayGrayBufferAsync();
  } else {
    renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  }
}

// Keyed by everything that changes the decoded sleep output (FrameCache adds
// the file identity and firmware version).
std::string sleepCachePath(const GfxRenderer& renderer, const std::string& sourcePath, FsFile& file, bool gray) {
  char variant[64];
  snprintf(variant, sizeof(variant), "sleep2|%d|%d|%d|%d|%d|%d|%d|%d", static_cast<int>(SETTINGS.sleepScreenCoverMode),
           static_cast<int>(SETTINGS.sleepScreenCoverFilter), static_cast<int>(renderer.getOrientation()),
           renderer.getScreenWidth(), renderer.getScreenHeight(), gray ? 1 : 0, imageGrayLevels[1], imageGrayLevels[2]);
  return frameCachePath(sourcePath, file, variant);
}

bool sleepBitmapHasGray(const Bitmap& bitmap) {
  return bitmap.hasGreyscale() &&
         SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
}

// Images the single decode pass cannot draw well: it leaves small ones small and
// skips pixels when it crops. It already averages oversized high-color images in the other modes.
bool sleepBitmapNeedsConversion(const GfxRenderer& renderer, const Bitmap& bitmap) {
  const int width = bitmap.getWidth();
  const int height = bitmap.getHeight();
  const bool crop = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  if (!crop && !bitmap.hasNativePalette() &&
      (width > renderer.getScreenWidth() || height > renderer.getScreenHeight())) {
    return false;
  }
  GifCommon::ImageLayout layout;
  return GifCommon::calculateLayout(width, height, renderer.getScreenWidth(), renderer.getScreenHeight(), crop,
                                    layout) &&
         (layout.width != width || layout.height != height);
}

bool sleepCoverFilterInvertsGeneratedScreen() {
  return SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE;
}

// Fills the letterbox/pillarbox margins left by a centered image at [left,right)x[top,bottom)
// by sampling `sourceStateAt(col, row)` for each margin pixel, skipping the drawn image area.
template <typename SourceStateFn>
void fillMargins(const GfxRenderer& renderer, int left, int top, int right, int bottom, int pageWidth, int pageHeight,
                 SourceStateFn sourceStateAt) {
  if (left >= right || top >= bottom) return;

  for (int row = 0; row < top; ++row)
    for (int col = 0; col < pageWidth; ++col) renderer.drawPixel(col, row, sourceStateAt(col, row));
  for (int row = bottom; row < pageHeight; ++row)
    for (int col = 0; col < pageWidth; ++col) renderer.drawPixel(col, row, sourceStateAt(col, row));
  for (int row = top; row < bottom; ++row) {
    for (int col = 0; col < left; ++col) renderer.drawPixel(col, row, sourceStateAt(col, row));
    for (int col = right; col < pageWidth; ++col) renderer.drawPixel(col, row, sourceStateAt(col, row));
  }
}

// Reflects `c` back and forth across [lo, hi) so an offset arbitrarily far outside the
// range still maps to a valid in-range coordinate (mirror-repeat, like GL_MIRRORED_REPEAT).
int mirrorCoordinate(int c, int lo, int hi) {
  const int n = hi - lo;
  if (n <= 1) return lo;
  const int period = 2 * n;
  int d = (c - lo) % period;
  if (d < 0) d += period;
  return d < n ? lo + d : lo + (period - 1 - d);
}

// Fills the letterbox/pillarbox margins left by a centered image with clamped
// copies of its nearest edge pixel, instead of leaving them blank/white.
void extendBitmapEdges(const GfxRenderer& renderer, int drawX, int drawY, int drawWidth, int drawHeight, int pageWidth,
                       int pageHeight) {
  if (drawWidth <= 0 || drawHeight <= 0) return;
  const int left = std::clamp(drawX, 0, pageWidth);
  const int top = std::clamp(drawY, 0, pageHeight);
  const int right = std::clamp(drawX + drawWidth, 0, pageWidth);
  const int bottom = std::clamp(drawY + drawHeight, 0, pageHeight);

  fillMargins(renderer, left, top, right, bottom, pageWidth, pageHeight, [&](int col, int row) {
    const int srcX = std::clamp(col, left, right - 1);
    const int srcY = std::clamp(row, top, bottom - 1);
    return renderer.isPixelBlack(srcX, srcY);
  });
}

// Same as extendBitmapEdges, but reflects the drawn image outward into the margins
// instead of repeating a single edge pixel, so the fill keeps the cover's texture.
void mirrorBitmapEdges(const GfxRenderer& renderer, int drawX, int drawY, int drawWidth, int drawHeight, int pageWidth,
                       int pageHeight) {
  if (drawWidth <= 0 || drawHeight <= 0) return;
  const int left = std::clamp(drawX, 0, pageWidth);
  const int top = std::clamp(drawY, 0, pageHeight);
  const int right = std::clamp(drawX + drawWidth, 0, pageWidth);
  const int bottom = std::clamp(drawY + drawHeight, 0, pageHeight);

  fillMargins(renderer, left, top, right, bottom, pageWidth, pageHeight, [&](int col, int row) {
    const int srcX = mirrorCoordinate(col, left, right);
    const int srcY = mirrorCoordinate(row, top, bottom);
    return renderer.isPixelBlack(srcX, srcY);
  });
}

void hideOverlayBatteryStrip(const GfxRenderer& renderer) {
  if (!SETTINGS.readerStatusBar(ReaderStatusBarPosition::Bottom).contains(ReaderStatusBarItem::Battery)) {
    return;
  }

  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);

  const int statusBarHeight = UITheme::getInstance().getStatusBarHeight(renderer);
  if (statusBarHeight <= 0) {
    return;
  }

  const int textY = renderer.getScreenHeight() - statusBarHeight - orientedMarginBottom - 4;
  const auto batteryStyle = SETTINGS.readerStatusBar(ReaderStatusBarPosition::Bottom).batteryStyle;
  const bool showBatteryIcon = batteryStyle != ReaderStatusBarBatteryStyle::PercentOnly;
  const bool showBatteryPercentage = batteryStyle != ReaderStatusBarBatteryStyle::IconOnly;

  // Reserve the full left-side status indicator lane used by bookmark + battery.
  // This keeps chapter/progress text readable while removing the battery glance target.
  static constexpr int bookmarkReserveWidth = 13;  // bookmark width + gap from BaseTheme::drawReaderStatusBar()
  static constexpr int batteryPercentSpacing = 4;  // matches BaseTheme::batteryPercentSpacing
  const int fontId = UITheme::getReaderStatusBarFontId();
  const int clearWidth =
      bookmarkReserveWidth + (showBatteryIcon ? metrics.batteryWidth : 0) +
      (showBatteryPercentage ? (showBatteryIcon ? batteryPercentSpacing : 0) + renderer.getTextWidth(fontId, "100%")
                             : 0);
  const int clearHeight =
      std::max(renderer.getTextHeight(fontId),
               metrics.batteryHeight + 6 + renderer.getLineHeight(fontId) - renderer.getLineHeight(SMALL_FONT_ID));

  renderer.fillRect(metrics.statusBarHorizontalMargin + orientedMarginLeft + 1, textY, clearWidth, clearHeight, false);
}

// Per-overlay state for the row handler.
struct PngOverlayCtx {
  GfxRenderer* renderer;
  int screenW;
  int screenH;
  int srcWidth;
  int dstWidth;
  int dstX;
  int dstY;
  float yScale;
  int lastDstY;
};

// Draw one decoded PNG row for overlay compositing.
// Transparent pixels (alpha < 128) are skipped so the reader page shows through.
// Opaque pixels are drawn in their grayscale brightness (dark → black, light → white).
void pngOverlayDrawRow(PngOverlayCtx* ctx, const PngRowDecoder& png, const int srcY, const uint8_t* pixels) {
  const int destY = ctx->dstY + (int)(srcY * ctx->yScale);
  if (destY == ctx->lastDstY) return;  // skip duplicate rows from Y scaling
  ctx->lastDstY = destY;
  if (destY < 0 || destY >= ctx->screenH) return;

  const int srcWidth = ctx->srcWidth;
  const int dstWidth = ctx->dstWidth;
  const auto pixelType = png.colorType();
  const uint8_t bitDepth = png.bitDepth();
  const uint8_t* palette = png.palette();
  const bool hasAlpha = png.hasAlpha();
  // tRNS color key for Rgb/Gray images (-1 when none).
  const int32_t transparentColor = png.transparentColor();

  int srcX = 0, error = 0;
  for (int dstX = 0; dstX < dstWidth; dstX++) {
    const int outX = ctx->dstX + dstX;
    if (outX >= 0 && outX < ctx->screenW) {
      uint8_t alpha = 255, gray = 0;
      switch (pixelType) {
        case PngRowDecoder::Rgba: {
          const uint8_t* p = &pixels[srcX * 4];
          alpha = p[3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          break;
        }
        case PngRowDecoder::GrayAlpha:
          gray = pixels[srcX * 2];
          alpha = pixels[srcX * 2 + 1];
          break;
        case PngRowDecoder::Rgb: {
          const uint8_t* p = &pixels[srcX * 3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          // tRNS color-key: if pixel matches the designated transparent color, skip it
          if (transparentColor >= 0 && p[0] == (uint8_t)((transparentColor >> 16) & 0xFF) &&
              p[1] == (uint8_t)((transparentColor >> 8) & 0xFF) && p[2] == (uint8_t)(transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        }
        case PngRowDecoder::Gray: {
          const uint8_t value = PngRowDecoder::sample(pixels, srcX, bitDepth);
          gray = PngRowDecoder::sampleToByte(value, bitDepth);
          // tRNS color-key: transparent gray value stored in low byte
          if (transparentColor >= 0 && value == (uint8_t)(transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        }
        case PngRowDecoder::Palette:
          if (palette) {
            const uint8_t idx = PngRowDecoder::sample(pixels, srcX, bitDepth);
            const uint8_t* p = &palette[idx * 3];
            gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
            if (hasAlpha) alpha = palette[768 + idx];
          }
          break;
        default:
          gray = pixels[srcX];
          break;
      }

      if (alpha >= 128) {
        const auto mode = ctx->renderer->getRenderMode();
        if (mode == GfxRenderer::BW) {
          ctx->renderer->drawPixel(outX, destY, gray < 128);  // true = black, false = white
        } else {
          const auto pixel =
              grayPlanePixel(gray >> 6, mode == GfxRenderer::GRAYSCALE_MSB, ctx->renderer->grayPlanesAreAbsolute());
          if (pixel.write) ctx->renderer->drawPixel(outX, destY, pixel.black);
        }
      }
      // alpha < 128: transparent — leave the reader page pixel intact
    }

    // Bresenham-style X stepping (handles downscaling; 1:1 when srcWidth == dstWidth)
    error += srcWidth;
    while (error >= dstWidth) {
      error -= dstWidth;
      srcX++;
    }
  }
}

std::string filenameFromPath(const std::string& path) {
  const size_t lastSlash = path.find_last_of('/');
  return lastSlash == std::string::npos ? path : path.substr(lastSlash + 1);
}

std::string recentTitleForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book = std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) {
    return candidate.path == path && !candidate.title.empty();
  });
  return book == books.end() ? std::string{} : book->title;
}

RecentBook recentBookForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book =
      std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) { return candidate.path == path; });
  if (book != books.end()) {
    return *book;
  }

  RecentBook loadedBook = RECENT_BOOKS.getDataFromBook(path);
  if (loadedBook.title.empty()) {
    loadedBook.title = filenameFromPath(path);
  }
  return loadedBook;
}

std::string bookStatsCachePathFor(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    return Epub::cachePathForFilePath(path, "/.crossdink");
  }
  if (FsHelpers::hasXtcExtension(path)) {
    return Xtc(path, "/.crossdink").getCachePath();
  }
  return {};
}

BookReadingStats loadBookStatsForPath(const std::string& path) {
  const std::string cachePath = bookStatsCachePathFor(path);
  if (cachePath.empty()) {
    return BookReadingStats{};
  }
  BookReadingStats stats = BookReadingStats::load(cachePath);
  if (!BookStatsTracking::isEnabled(cachePath)) {
    BookReadingStats paceOnly;
    paceOnly.setAverageForwardPageMillis(stats.averageForwardPageMillis());
    paceOnly.paceSampleCount = stats.paceSampleCount;
    paceOnly.estimatedTimeLeftSeconds = stats.estimatedTimeLeftSeconds;
    return paceOnly;
  }
  return stats;
}

std::string loadChapterTitleForPath(const std::string& path) {
  if (!FsHelpers::hasEpubExtension(path)) {
    return {};
  }

  Epub epub(path, "/.crossdink");
  if (!epub.load(false, true, Epub::XLocationLoadMode::Skip)) {
    return {};
  }

  EpubReaderUtils::Progress progress;
  if (!EpubReaderUtils::loadProgress(epub, progress, "SLP")) {
    return {};
  }

  const auto spineItem = epub.getSpineItem(progress.spineIndex);
  if (spineItem.tocIndex < 0) {
    return {};
  }

  const auto tocItem = epub.getTocItem(spineItem.tocIndex);
  return tocItem.title;
}

enum class OverlayDrawResult : uint8_t { NotFound, Drawn, Failed };

enum class SleepImageMode : uint8_t { Custom, Overlay };

struct SleepImageSelection {
  std::string path;
  bool isPng = false;
};

bool isBmpSleepImagePath(const std::string& path) { return FsHelpers::hasBmpExtension(path); }

bool isPngSleepImagePath(const std::string& path) { return FsHelpers::hasPngExtension(path); }

bool tryOpenSleepDirectory(FsFile& dir, std::string& sleepDir, const std::string& candidate) {
  if (candidate.empty()) {
    return false;
  }

  dir = Storage.open(candidate.c_str());
  if (dir && dir.isDirectory()) {
    sleepDir = candidate;
    return true;
  }

  if (dir) {
    dir.close();
  }
  return false;
}

bool resolvePreferredSleepDirectory(std::string& sleepDir) {
  sleepDir.clear();

  const auto folderExists = [&sleepDir](const std::string& candidate) {
    if (candidate.empty() || !Storage.exists(candidate.c_str())) return false;
    sleepDir = candidate;
    return true;
  };

  if (folderExists(APP_STATE.preferredSleepFolderPath)) return true;

  if (!APP_STATE.preferredSleepFolderPath.empty()) {
    LOG_INF("SLP", "Preferred sleep folder missing, falling back: %s", APP_STATE.preferredSleepFolderPath.c_str());
  }

  char defaultSleepDir[16];
  if (FsHelpers::resolveRootDirectoryIgnoreCase("/.sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
      folderExists(defaultSleepDir)) {
    return true;
  }
  return FsHelpers::resolveRootDirectoryIgnoreCase("/sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
         folderExists(defaultSleepDir);
}

bool openPreferredSleepDirectory(FsFile& dir, std::string& sleepDir) {
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  return tryOpenSleepDirectory(dir, sleepDir, sleepDir);
}

bool selectPinnedSleepImage(SleepImageMode mode, SleepImageSelection& selection) {
  const std::string& favorite = APP_STATE.favoriteSleepImagePath;
  if (favorite.empty()) {
    return false;
  }

  if (!Storage.exists(favorite.c_str())) {
    LOG_INF("SLP", "Pinned sleep image missing, falling back: %s", favorite.c_str());
    return false;
  }

  if (isBmpSleepImagePath(favorite)) {
    selection.path = favorite;
    selection.isPng = false;
    return true;
  }

  if (isPngSleepImagePath(favorite)) {
    if (mode == SleepImageMode::Overlay) {
      selection.path = favorite;
      selection.isPng = true;
      return true;
    }

    LOG_INF("SLP", "Pinned PNG sleep image requires Page Overlay mode, falling back: %s", favorite.c_str());
    return false;
  }

  LOG_ERR("SLP", "Pinned sleep image has unsupported extension: %s", favorite.c_str());
  return false;
}

bool selectRandomSleepImage(SleepImageMode mode, SleepImageSelection& selection, bool validateBmpHeaders = false,
                            bool bmpOnly = false) {
  FsFile dir;
  std::string sleepDir;
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  const bool allowPng = mode == SleepImageMode::Overlay && !bmpOnly;
  ImageFolderIndex::Selection indexedSelection;
  if (ImageFolderIndex::select(sleepDir, allowPng, validateBmpHeaders, APP_STATE.recentSleepImages,
                               CrossPointState::SLEEP_RECENT_COUNT, APP_STATE.recentSleepPos, APP_STATE.recentSleepFill,
                               std::min(APP_STATE.recentSleepFill, CrossPointState::SLEEP_RECENT_COUNT),
                               indexedSelection)) {
    selection.path = std::move(indexedSelection.path);
    selection.isPng = indexedSelection.isPng;
    APP_STATE.pushRecentSleep(indexedSelection.index);  // main.cpp saves it once the sleep screen is up
    return true;
  }

  // Cache creation is best-effort. Reopen the directory only for the legacy
  // reservoir fallback when the cache could not be loaded or written.
  if (!openPreferredSleepDirectory(dir, sleepDir)) return false;

  // Keep one reservoir for every candidate and one that excludes recent images.
  // This avoids holding the whole directory in RAM or opening every BMP just to
  // parse its header before picking one.
  std::string nonRecentPath;
  uint16_t candidateCount = 0;
  uint16_t selectedIndex = 0;
  uint16_t nonRecentCount = 0;
  uint16_t nonRecentIndex = 0;
  const uint8_t recentWindow = std::min(APP_STATE.recentSleepFill, CrossPointState::SLEEP_RECENT_COUNT);
  const auto setSleepImagePath = [&](std::string& path, std::string_view filename) {
    path = sleepDir;
    path += '/';
    path.append(filename.data(), filename.size());
  };
  char name[500];
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) {
      file.close();
      continue;
    }

    file.getName(name, sizeof(name));
    const std::string_view filename(name);
    if (filename.empty() || filename.front() == '.') {
      file.close();
      continue;
    }

    const bool isBmp = FsHelpers::hasBmpExtension(filename);
    const bool isPng = allowPng && FsHelpers::hasPngExtension(filename);
    if (!isBmp && !isPng) {
      file.close();
      continue;
    }

    // The normal path defers this SD read until after selection so folders with
    // many wallpapers stay fast. Only use the slower validation pass after a
    // selected BMP failed to render.
    if (isBmp && validateBmpHeaders) {
      Bitmap bitmap(file);
      const BmpReaderError parseResult = bitmap.parseHeaders();
      if (parseResult != BmpReaderError::Ok) {
        LOG_ERR("SLP", "Skipping invalid BMP sleep image %s/%.*s: %s", sleepDir.c_str(),
                static_cast<int>(filename.size()), filename.data(), Bitmap::errorToString(parseResult));
        file.close();
        continue;
      }
    }

    if (candidateCount == UINT16_MAX) {
      file.close();
      continue;
    }

    candidateCount++;
    const uint16_t candidateIndex = candidateCount - 1;
    if (random(candidateCount) == 0) {
      setSleepImagePath(selection.path, filename);
      selectedIndex = candidateIndex;
    }

    if (!APP_STATE.isRecentSleep(candidateIndex, recentWindow)) {
      nonRecentCount++;
      if (random(nonRecentCount) == 0) {
        setSleepImagePath(nonRecentPath, filename);
        nonRecentIndex = candidateIndex;
      }
    }
    file.close();
  }
  dir.close();

  if (candidateCount == 0) {
    return false;
  }

  if (nonRecentCount > 0) {
    selection.path = std::move(nonRecentPath);
    selectedIndex = nonRecentIndex;
  }

  // With fewer images than the recent-history window, every candidate can be
  // recent. Fall back to the all-candidates reservoir so a custom sleep screen
  // still renders.
  APP_STATE.pushRecentSleep(selectedIndex);
  selection.isPng = FsHelpers::hasPngExtension(selection.path);
  return true;
}

}  // namespace

// Start every generated sleep screen from the same panel state, however long
// the outgoing screen sat idle: cut the booster, so the next refresh powers on
// fresh and a Direct gray cover takes the reset + OEM power cycle instead of
// loading its power registers into pumps that may have idled on since the last
// draw (auto-sleep only). Only Direct gray reads the panel temperature (its
// VCOM); B/W screens skip the ~106 ms idle read and reuse the last sample.
void SleepActivity::idlePanel(const bool directGray) const {
  panelIdlePending = false;
#ifndef SIMULATOR
  // cppcheck-suppress unreadVariable ; read by LOG_DBG, which release builds compile out
  const bool panelWasOn = display.powerOffIdle(directGray);
  LOG_DBG("SLP", "Sleep draw: timeout=%d panelWasOn=%d lastDrfAgoMs=%lu", fromTimeout ? 1 : 0, panelWasOn ? 1 : 0,
          static_cast<unsigned long>(millis() - freeink::uc8179KbdTiming().doneMs));
#endif
}

void SleepActivity::onEnter() {
  Activity::onEnter();
  const bool renderQuickResume =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);

  // Sleep screens draw directly, outside ActivityManager's normal render path.
  // Quick Resume and Page Overlay retain the current screen, including its
  // Night Mode output. Generated sleep screens use their normal polarity.
  const bool retainPageColors =
      renderQuickResume || SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY;
  display.setInverted(retainPageColors && SETTINGS.screenInverted != 0);

  if (renderQuickResume) {
    return renderLastScreenSleepScreen();
  }

#ifndef SIMULATOR
  freeink::setUc8179KbdExperiment(nullptr);
#endif
  const auto sleepScreen = SETTINGS.sleepScreen;
  // X4 Pro and X4 Classic share a panel that can retain this high-contrast
  // transient update beneath the final OEM-style sleep refresh. Render only
  // the final sleep frame on that panel family.
  const bool showSleepPopup = !BoardConfig::isX4Pro() && !CROSSDINK_APP_DEVICE_X4CLASSIC;
  // Image screens on Direct gray panels idle the panel on a helper task while
  // the image decodes (renderBitmapSleepScreen); every other path idles it here.
  panelIdlePending = !showSleepPopup && renderer.supportsDirectGrayscale() &&
                     (sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM ||
                      sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER ||
                      sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM);
  if (!panelIdlePending) idlePanel(false);

  const bool sleepScreenUsesRecentBooks = sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP;
  const std::string& recentBookPath = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (sleepScreenUsesRecentBooks && !recentBookPath.empty()) {
    RECENT_BOOKS.ensureLoaded();
  }

  overlayBackgroundBufferStored =
      sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY && renderer.storeBwBuffer();

  // Show the popup in the orientation that was visible before reader exit restores
  // global settings. Reset to portrait afterwards so sleep screen layout stays unchanged.
  if (APP_STATE.lastSleepFromReader) {
    if (showSleepPopup) {
      renderer.setOrientation(sleepPopupOrientation);
      GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
    }
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  } else if (showSleepPopup) {
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
  }

  switch (sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BLANK):
      return renderBlankSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM):
      return renderCustomSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER):
      return renderCoverSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      if (APP_STATE.lastSleepFromReader) {
        return renderCoverSleepScreen();
      } else {
        return renderCustomSleepScreen();
      }
    case (CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY):
      return renderOverlaySleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP):
      if (!BookStatsTracking::isEnabled(bookStatsCachePathFor(recentBookPath))) return renderMinimalSleepScreen();
      return renderReadingStatsSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP):
      return renderMinimalSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP):
      if (!BookStatsTracking::isEnabled(bookStatsCachePathFor(recentBookPath))) return renderMinimalSleepScreen();
      return renderMinimalStatsSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP):
      return renderDashboardSleepScreen();
    default:
      return renderDefaultSleepScreen();
  }
}

bool SleepActivity::rendersBeforeExit(const std::string& currentBookPath, const bool fromTimeout) {
#if FREEINK_MCU_S3 && !defined(SIMULATOR)
  // The outgoing reader keeps its heap until onExit(); only PSRAM boards have
  // room to decode a sleep image alongside it.
  if (fromTimeout &&
      SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT) {
    return false;
  }
  switch (SETTINGS.sleepScreen) {
    case CrossPointSettings::SLEEP_SCREEN_MODE::DARK:
    case CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT:
    case CrossPointSettings::SLEEP_SCREEN_MODE::BLANK:
    case CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM:
      return true;
    case CrossPointSettings::SLEEP_SCREEN_MODE::COVER:
    case CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM: {
      if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM &&
          !APP_STATE.lastSleepFromReader) {
        return true;
      }
      // An uncached cover is extracted from the book, which needs the memory
      // the reader releases on exit. Keep the original order for that case.
      const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
      if (path.empty()) return true;
      const bool absolute = display.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported() &&
                            SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
      const bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
      return !SleepCoverAssets::cachedCoverPathFor(path, cropped, absolute).empty();
    }
    default:
      // Stats, recent-book and overlay screens read what the reader saves on
      // exit; Quick Resume snapshots the live frame in its own path.
      return false;
  }
#else
  (void)currentBookPath;
  (void)fromTimeout;
  return false;
#endif
}

bool SleepActivity::renderCustomSleepBmp(const std::string& path) const {
  FsFile file;
  if (!Storage.openFileForRead("SLP", path, file)) {
    LOG_ERR("SLP", "Failed to open custom sleep image: %s", path.c_str());
    return false;
  }

  LOG_INF("SLP", "Loading custom sleep image: %s", path.c_str());
  // Use image-specific gray levels only when the panel accepts complete planes.
  const bool imageLevels = renderer.supportsAbsoluteGrayscale() &&
                           SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
  Bitmap bitmap(file, true, imageLevels);
  const BmpReaderError parseResult = bitmap.parseHeaders();
  if (parseResult != BmpReaderError::Ok) {
    LOG_ERR("SLP", "Failed to parse custom sleep BMP %s: %s", path.c_str(), Bitmap::errorToString(parseResult));
    file.close();
    return false;
  }

  const std::string cachePath = sleepCachePath(renderer, path, file, sleepBitmapHasGray(bitmap));
  if (sleepBitmapNeedsConversion(renderer, bitmap) && !Storage.exists(cachePath.c_str())) {
    // Runs once per image: the decoded frame is cached after it is shown. Gray
    // frames are only cached with Direct gray and PSRAM (renderBitmapSleepScreen);
    // without them (Sticky) the resized image is kept instead.
    const bool cachesFrame = !sleepBitmapHasGray(bitmap) || (imageLevels && renderer.supportsDirectGrayscale());
    const std::string keptPath = cachePath + ".bmp";
    std::string resizedPath = "/.crossdink/sleep_resized.bmp";
    FsFile resized;
    bool ok = !cachesFrame && Storage.exists(keptPath.c_str());
    if (ok) {
      resizedPath = keptPath;
    } else {
      ok = Storage.openFileForWrite("SLP", resizedPath, resized) &&
           BmpToBmpConverter::bmpFileToBmpStream(
               file, resized, renderer.getScreenWidth(), renderer.getScreenHeight(),
               SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP, imageLevels);
      if (resized.isOpen()) ok = resized.close() && ok;
      if (ok && !cachesFrame && makeRoomInFrameCache() && Storage.rename(resizedPath.c_str(), keptPath.c_str())) {
        resizedPath = keptPath;
      }
    }
    if (ok && Storage.openFileForRead("SLP", resizedPath, resized)) {
      Bitmap resizedBitmap(resized);
      ok = resizedBitmap.parseHeaders() == BmpReaderError::Ok &&
           renderBitmapSleepScreen(resizedBitmap, resized, cachePath);
      resized.close();
    } else {
      ok = false;
    }
    if (!ok || resizedPath != keptPath) Storage.remove(resizedPath.c_str());
    if (ok) {
      file.close();
      return true;
    }
    LOG_ERR("SLP", "Failed to resize sleep image, drawing it directly: %s", path.c_str());
    bitmap.rewindToData();
  }

  const bool success = renderBitmapSleepScreen(bitmap, file, cachePath);
  file.close();
  return success;
}

void SleepActivity::renderCustomSleepScreen() const {
  SleepImageSelection selection;
  if (selectPinnedSleepImage(SleepImageMode::Custom, selection) && renderCustomSleepBmp(selection.path)) {
    return;
  }

  if (selectRandomSleepImage(SleepImageMode::Custom, selection) && renderCustomSleepBmp(selection.path)) {
    return;
  }

  // A corrupt BMP should not make an otherwise valid custom folder fall back
  // to the dark default screen. Re-scan only on this error path and choose
  // from the files whose headers are valid.
  if (!selection.path.empty() && selectRandomSleepImage(SleepImageMode::Custom, selection, true) &&
      renderCustomSleepBmp(selection.path)) {
    return;
  }

  // Look for sleep.bmp on the root of the sd card to determine if we should
  // render a custom sleep screen instead of the default.
  if (renderCustomSleepBmp("/sleep.bmp")) return;

  renderDefaultSleepScreen();
}

// Sleep screens paint with a single HALF refresh (stock parity): the OEM X4
// firmware's only clean refresh in normal operation is the single-pass 0xD7
// sequence, used once for the sleep image. It never runs the multi-flash GC
// waveform (0xF7) that FULL_REFRESH selects (#2471's blinking complaint).
void SleepActivity::renderDefaultSleepScreen() const {
  // Page Overlay can fall back here after keeping the reader's Night Mode.
  display.setInverted(false);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSDINK), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_SLEEPING));

  // Make sleep screen dark unless light is selected in settings
  const bool lightSleepScreen = SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT;
  if (!lightSleepScreen) {
    renderer.invertScreen();
  }

#ifdef CROSSDINK_SHOW_SLEEP_BUILD_INFO
  const std::string buildInfo = std::string(CROSSDINK_BUILD_ENV) + " " + AppVersion::version();
  const std::string visibleBuildInfo =
      renderer.truncatedText(SMALL_FONT_ID, buildInfo.c_str(), pageWidth - sleepBuildInfoSideMargin * 2);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 118, visibleBuildInfo.c_str(), lightSleepScreen);
#endif

  if (panelIdlePending) idlePanel(false);  // custom and cover fallbacks
  refreshSleepFrame(renderer);
}

bool SleepActivity::renderBitmapSleepScreen(Bitmap& bitmap, FsFile& file, const std::string& cachePath) const {
  int x, y;
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  float cropX = 0, cropY = 0;
  const bool extendEdges = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::EXTEND;
  const bool mirrorEdges = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::EXTEND_MIRROR;

  // Average source pixels before dithering on the screen-sized grid: skipping
  // pixels can erase thin details, while resizing dithered pixels creates seams.
  if ((SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::FIT || extendEdges ||
       mirrorEdges) &&
      (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight)) {
    const float scale = std::min(static_cast<float>(pageWidth) / bitmap.getWidth(),
                                 static_cast<float>(pageHeight) / bitmap.getHeight());
    const int targetWidth = static_cast<int>(std::floor((bitmap.getWidth() - 1) * scale)) + 1;
    const int targetHeight = static_cast<int>(std::floor((bitmap.getHeight() - 1) * scale)) + 1;
    bitmap.setDitheredOutputSize(targetWidth, targetHeight);
  }

  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    // image will scale, make sure placement is right
    float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);

    if (ratio > screenRatio) {
      // image wider than viewport ratio, scaled down image needs to be centered vertically
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropX = 1.0f - (screenRatio / ratio);
        ratio = (1.0f - cropX) * static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      }
      x = 0;
      y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
    } else {
      // image taller than viewport ratio, scaled down image needs to be centered horizontally
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropY = 1.0f - (ratio / screenRatio);
        ratio = static_cast<float>(bitmap.getWidth()) / ((1.0f - cropY) * static_cast<float>(bitmap.getHeight()));
      }
      x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
      y = 0;
    }
  } else {
    // center the image
    x = (pageWidth - bitmap.getWidth()) / 2;
    y = (pageHeight - bitmap.getHeight()) / 2;
  }

  renderer.clearScreen();

  const bool hasGreyscale = sleepBitmapHasGray(bitmap);

  // The margin helpers need the rectangle drawBitmap actually covers. It only
  // matches the bitmap size when setDitheredOutputSize() pre-scaled it; otherwise
  // drawBitmap scales an oversized image itself (Extend modes never crop).
  int drawnWidth = bitmap.getWidth();
  int drawnHeight = bitmap.getHeight();
  if (drawnWidth > pageWidth || drawnHeight > pageHeight) {
    const float scale = std::min(static_cast<float>(pageWidth) / static_cast<float>(drawnWidth),
                                 static_cast<float>(pageHeight) / static_cast<float>(drawnHeight));
    drawnWidth = static_cast<int>(std::floor((drawnWidth - 1) * scale)) + 1;
    drawnHeight = static_cast<int>(std::floor((drawnHeight - 1) * scale)) + 1;
  }

  // Prefer the Direct waveform where the panel implements it: it folds the B/W
  // base into the grayscale pass rather than pushing a separate base refresh
  // first. Keep `absolute` on the Absolute probe alone so it matches what the
  // callers pass to SleepCoverAssets and the Bitmap dither/level mode; Direct
  // is only ever an upgrade on top of it, never a substitute.
  const bool absolute = renderer.supportsAbsoluteGrayscale();
  const bool direct = absolute && renderer.supportsDirectGrayscale();
  // Direct gray with PSRAM: decode the image once into both planes, as the image
  // viewer does, while a helper task idles the panel (temperature read + POF) and
  // loads the Direct gray setup. SD is SDMMC on these boards, off the panel's SPI.
  // The PON stays after the decode, in displayGrayBuffer().
  const size_t planeBytes = static_cast<size_t>(renderer.getDisplayWidthBytes()) * renderer.getDisplayHeight();
  HeapByteBuffer lsb;
  HeapByteBuffer msb;
  if (hasGreyscale && direct && psramHeapAvailable()) {
    lsb = makePsramByteBufferNoThrow(planeBytes);
    if (lsb) msb = makePsramByteBufferNoThrow(planeBytes);
    if (!msb)
      LOG_ERR("SLP", "No PSRAM for sleep image planes (%u B); decoding per plane",
              static_cast<unsigned>(2 * planeBytes));
  }
  if (msb) {
    [[maybe_unused]] const unsigned long startMs = millis();
    struct PanelPrep {
      const SleepActivity* activity;
      bool baseShown;
    } prep{this, false};
    const auto preparePanel = [](void* ctx) {
      auto& p = *static_cast<PanelPrep*>(ctx);
      if (p.activity->panelIdlePending) p.activity->idlePanel(true);
      p.baseShown = display.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::HALF_REFRESH, false);
    };
    // Keeps the CPU at full speed for the decode while the panel task waits on BUSY.
    powerManager.beginBackgroundWork();
    WorkerTask panelTask;
    if (!panelTask.start(preparePanel, &prep, 4096, "SleepPanel", /*uiCore=*/true)) preparePanel(&prep);
    uint8_t* const planes[] = {lsb.get(), msb.get()};
    const bool cacheHit = readFrameCache(cachePath, planes, 2, planeBytes);
    bool decoded = cacheHit;
    if (!cacheHit) {
      memset(lsb.get(), 0xFF, planeBytes);  // absolute white margins
      memset(msb.get(), 0xFF, planeBytes);
      DirectPixelWriter::levelPlanes[0] = lsb.get();
      DirectPixelWriter::levelPlanes[1] = msb.get();
      decoded = bitmap.rewindToData() == BmpReaderError::Ok &&
                decodeBmpLevelPlanes(renderer, bitmap, file, x, y, pageWidth, pageHeight, cropX, cropY);
      DirectPixelWriter::levelPlanes[0] = DirectPixelWriter::levelPlanes[1] = nullptr;
    }
    [[maybe_unused]] const unsigned long decodedMs = millis();
    panelTask.join();
    powerManager.endBackgroundWork();
    if (cacheHit) {
      LOG_INF("SLP", "Sleep cache hit in %lu ms, panel ready %lu ms later", decodedMs - startMs, millis() - decodedMs);
    } else {
      LOG_DBG("SLP", "Sleep image decoded once in %lu ms, panel ready %lu ms later", decodedMs - startMs,
              millis() - decodedMs);
    }
    if (!decoded) {
      LOG_ERR("SLP", "Failed to decode sleep image");
      return false;
    }
    if (!prep.baseShown) return false;
    if (!cacheHit && (extendEdges || mirrorEdges)) {
      for (uint8_t* plane : {lsb.get(), msb.get()}) {
        renderer.beginStripTarget(plane, 0, renderer.getDisplayHeight());
        if (extendEdges) {
          extendBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
        } else {
          mirrorBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
        }
        renderer.endStripTarget();
      }
    }
    renderer.copyGrayscalePlanes(lsb.get(), msb.get());
    refreshSleepGrayFrame(renderer);
    if (!cacheHit) writeFrameCache(cachePath, planes, 2, planeBytes);  // the image is on the glass
    return true;
  }
  if (panelIdlePending) idlePanel(hasGreyscale && direct);
  // Direct starts from the two complete gray planes and never reads the B/W
  // frame buffer, so a B/W render ahead of it would be a whole image decode
  // that the LSB pass immediately clears. Absolute and Overlay bases still
  // push the B/W frame, so they keep it.
  const bool drawBwFrame = !hasGreyscale || !direct;
  [[maybe_unused]] const unsigned long decodeStartMs = millis();

  uint8_t* const frame[] = {renderer.getFrameBuffer()};
  if (!hasGreyscale) {
    if (readFrameCache(cachePath, frame, 1, renderer.getBufferSize())) {
      LOG_INF("SLP", "Sleep cache hit in %lu ms", millis() - decodeStartMs);
      refreshSleepFrame(renderer);
      return true;
    }
    renderer.clearScreen();  // a failed read may have left part of a frame
  }

  if (drawBwFrame) {
    if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY)) return false;

    if (extendEdges) {
      extendBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
    } else if (mirrorEdges) {
      mirrorBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
    }

    if (SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE) {
      renderer.invertScreen();
    }
  }

  if (!hasGreyscale) {
    refreshSleepFrame(renderer);
    writeFrameCache(cachePath, frame, 1, renderer.getBufferSize());  // under the async refresh
    return true;
  }

  if (absolute) {
    if (!(direct ? renderer.displayDirectGrayscaleBase() : renderer.displayAbsoluteGrayscaleBase())) return false;
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    if (bitmap.rewindToData() != BmpReaderError::Ok) {
      LOG_ERR("SLP", "Failed to rewind sleep image");
      renderer.setRenderMode(GfxRenderer::BW);
      return false;
    }
    // Absolute white margins must be present in both complete planes.
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY)) {
      renderer.setRenderMode(GfxRenderer::BW);
      return false;
    }
    if (extendEdges) {
      extendBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
    } else if (mirrorEdges) {
      mirrorBitmapEdges(renderer, x, y, drawnWidth, drawnHeight, pageWidth, pageHeight);
    }
    if (mode == GfxRenderer::GRAYSCALE_LSB)
      renderer.copyGrayscaleLsbBuffers();
    else
      renderer.copyGrayscaleMsbBuffers();
  }
  LOG_DBG("SLP", "Sleep image decoded in %lu ms (%d passes)", millis() - decodeStartMs, drawBwFrame ? 3 : 2);
  refreshSleepGrayFrame(renderer);
  renderer.setRenderMode(GfxRenderer::BW);
  return true;
}

void SleepActivity::renderCoverSleepScreen() const {
  void (SleepActivity::*renderNoCoverSleepScreen)() const;
  switch (SETTINGS.sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      renderNoCoverSleepScreen = &SleepActivity::renderCustomSleepScreen;
      break;
    default:
      renderNoCoverSleepScreen = &SleepActivity::renderDefaultSleepScreen;
      break;
  }

  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  const bool absolute = renderer.supportsAbsoluteGrayscale() &&
                        SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
  bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  std::string coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, absolute);
  if (coverBmpPath.empty() && SleepCoverAssets::prepareFullCoverForPath(path, cropped, &renderer, absolute)) {
    coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, absolute);
  }
  if (coverBmpPath.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  FsFile file;
  if (Storage.openFileForRead("SLP", coverBmpPath, file)) {
    Bitmap bitmap(file, absolute, absolute);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Rendering sleep cover: %s", coverBmpPath.c_str());
      const bool success = renderBitmapSleepScreen(
          bitmap, file, sleepCachePath(renderer, coverBmpPath, file, sleepBitmapHasGray(bitmap)));
      file.close();
      if (success) return;
    }
  }

  file.close();
  return (this->*renderNoCoverSleepScreen)();
}

void SleepActivity::renderReadingStatsSleepScreen() const {
  BookReadingStats bookStats;
  std::string bookTitle = tr(STR_READING_STATS);
  float progressPercent = -1.0f;

  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (!path.empty()) {
    const std::string recentTitle = recentTitleForPath(path);
    bookTitle = recentTitle.empty() ? filenameFromPath(path) : recentTitle;

    bookStats = loadBookStatsForPath(path);
    progressPercent = RecentBookProgress::loadPercent(recentBookForPath(path));
  }

  if (!halClock.isAvailable()) {
    const GlobalReadingStats deviceStats = GlobalReadingStats::load();
    const bool hasSyncedStats = GlobalReadingStats::hasSyncedStats();
    const GlobalReadingStats allDevicesStats =
        hasSyncedStats ? GlobalReadingStats::loadAggregated(deviceStats) : GlobalReadingStats{};
    renderNoRtcCombinedStatsPage(renderer, nullptr, bookTitle, bookStats, progressPercent, false, 0, deviceStats,
                                 hasSyncedStats ? &allDevicesStats : nullptr, false);
  } else {
    renderPerBookStatsPage(renderer, nullptr, bookTitle, bookStats, progressPercent, false, 0, false, false, false);
  }
  if (!sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  refreshSleepFrame(renderer);
}

void SleepActivity::renderMinimalSleepScreen() const {
  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderDefaultSleepScreen();
  }

  RecentBook book = recentBookForPath(path);
  book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path);
  if (book.coverBmpPath.empty() && SleepCoverAssets::prepareMinimalCoverForPath(path, &renderer)) {
    book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path);
  }

  const BookReadingStats bookStats = loadBookStatsForPath(path);
  const float progressPercent = RecentBookProgress::loadPercent(book);
  MinimalTheme theme;
  theme.drawSleepScreen(renderer, book,
                        BookStatsTracking::isEnabled(bookStatsCachePathFor(path)) ? &bookStats : nullptr,
                        progressPercent, sleepCoverFilterInvertsGeneratedScreen());
  refreshSleepFrame(renderer);
}

void SleepActivity::renderMinimalStatsSleepScreen() const {
  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderDefaultSleepScreen();
  }

  RecentBook book = recentBookForPath(path);
  book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path);
  if (book.coverBmpPath.empty() && SleepCoverAssets::prepareMinimalCoverForPath(path, &renderer)) {
    book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path);
  }

  const BookReadingStats bookStats = loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const float progressPercent = RecentBookProgress::loadPercent(book);
  MinimalTheme theme;
  theme.drawStatsSleepScreen(renderer, book, &bookStats, &globalStats, progressPercent,
                             sleepCoverFilterInvertsGeneratedScreen());
  refreshSleepFrame(renderer);
}

void SleepActivity::renderDashboardSleepScreen() const {
  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderDefaultSleepScreen();
  }

  RecentBook book = recentBookForPath(path);
  const std::string fallbackCoverPath = book.coverBmpPath;
  book.coverBmpPath = SleepCoverAssets::cachedDashboardCoverPathFor(path);
  if (book.coverBmpPath.empty() && SleepCoverAssets::prepareDashboardCoverForPath(path, &renderer)) {
    book.coverBmpPath = SleepCoverAssets::cachedDashboardCoverPathFor(path);
  }
  if (book.coverBmpPath.empty()) {
    book.coverBmpPath = fallbackCoverPath;
  }

  const BookReadingStats bookStats = loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const float progressPercent = RecentBookProgress::loadPercent(book);
  const std::string chapterTitle = loadChapterTitleForPath(path);
  DashboardTheme theme;
  theme.drawSleepScreen(renderer, book, &bookStats, &globalStats, progressPercent, chapterTitle.c_str(),
                        sleepCoverFilterInvertsGeneratedScreen());
  refreshSleepFrame(renderer);
}

void SleepActivity::renderLastScreenSleepScreen() const {
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer);
  if (ReaderUtils::readerDarkModeEnabled()) {
    renderer.drawImageInverted(MoonIcon, safe.x, safe.y + safe.height - MOONICON_HEIGHT, MOONICON_WIDTH,
                               MOONICON_HEIGHT);
  } else {
    renderer.drawImage(MoonIcon, safe.x, safe.y + safe.height - MOONICON_HEIGHT, MOONICON_WIDTH, MOONICON_HEIGHT);
  }
  // Only the moon differs from the displayed frame, so a differential FAST
  // update avoids the flashing clean pass on an inverted night-mode page.
  if (gpio.deviceIsX3()) {
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

void SleepActivity::renderBlankSleepScreen() const {
  renderer.clearScreen();
  refreshSleepFrame(renderer);
}

void SleepActivity::renderOverlaySleepScreen() const {
  // Overlay pictures always use portrait orientation regardless of the reader's orientation preference.
  const auto savedOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Portrait);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const bool shouldUseReaderPageBackground = canSnapshotOverlayBackground;
  const std::string path = shouldUseReaderPageBackground
                               ? (currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath)
                               : std::string{};

  auto renderSavedReaderPage = [&]() -> bool {
    if (path.empty()) {
      return false;
    }

    if (FsHelpers::checkFileExtension(path, ".xtc") || FsHelpers::checkFileExtension(path, ".xtch")) {
      return XtcReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".txt")) {
      return TxtReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".epub")) {
      return EpubReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    return false;
  };
  const bool backgroundSupportsGrayscale =
      FsHelpers::checkFileExtension(path, ".txt") || FsHelpers::checkFileExtension(path, ".epub");
  bool backgroundWasRebuilt = false;
  bool backgroundAvailable = false;

  // Step 1: Restore the screen that was visible before the sleep popup. When
  // that snapshot is unavailable in the reader, rebuild from the saved position.
  if (overlayBackgroundBufferStored) {
    renderer.restoreBwBuffer();
    backgroundAvailable = true;
  } else if (shouldUseReaderPageBackground && !path.empty()) {
    backgroundWasRebuilt = renderSavedReaderPage();
    backgroundAvailable = backgroundWasRebuilt;

    if (!backgroundWasRebuilt) {
      LOG_DBG("SLP", "Page re-render failed, using white background");
      renderer.clearScreen();
    }
  } else {
    LOG_DBG("SLP", "No current screen snapshot available for overlay sleep screen");
    renderer.clearScreen();
  }

  // Remove the live battery strip from the preserved/reconstructed reader page so the
  // overlay sleep screen still shows chapter/progress details without the battery glance target.
  if (shouldUseReaderPageBackground && backgroundAvailable) {
    hideOverlayBatteryStrip(renderer);
  }

  // Step 2: Load the overlay image using the same selection logic as renderCustomSleepScreen.
  // BMP: white pixels are skipped (transparent via drawBitmap), black pixels composited on top.
  // PNG: pixels with alpha < 128 are skipped; opaque pixels are drawn with their grayscale value.
  auto tryDrawOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    FsFile file;
    if (!Storage.openFileForRead("SLP", filename, file)) {
      if (Storage.exists(filename.c_str())) {
        LOG_ERR("SLP", "BMP overlay exists but could not be opened: %s", filename.c_str());
        return OverlayDrawResult::Failed;
      }
      LOG_DBG("SLP", "BMP overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }
    // Keep dithering off here: error diffusion can make nominally white
    // transparent pixels visible over the preserved reader page.
    Bitmap bitmap(file);
    const BmpReaderError parseResult = bitmap.parseHeaders();
    if (parseResult != BmpReaderError::Ok) {
      LOG_ERR("SLP", "BMP overlay header parse failed for %s: %s", filename.c_str(),
              Bitmap::errorToString(parseResult));
      file.close();
      return OverlayDrawResult::Failed;
    }

    int x, y;
    float cropX = 0, cropY = 0;
    if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
      float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);
      if (ratio > screenRatio) {
        x = 0;
        y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
      } else {
        x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
        y = 0;
      }
    } else {
      x = (pageWidth - bitmap.getWidth()) / 2;
      y = (pageHeight - bitmap.getHeight()) / 2;
    }

    // Draw without clearScreen so the reader page remains in the frame buffer beneath
    LOG_INF("SLP", "Drawing BMP overlay: %s", filename.c_str());
    renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY);
    file.close();
    return OverlayDrawResult::Drawn;
  };

  bool pngOverlayGrayscaleDisplayed = false;
  bool pngOverlayFallbackMustUseDefault = false;
  auto tryDrawPngOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    if (!Storage.exists(filename.c_str())) {
      LOG_DBG("SLP", "PNG overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }

    // The reader activity has already released its document/layout state, and
    // Page Overlay has captured the page framebuffer. Its active SD-font glyph
    // cache is therefore regenerable and not needed for the final sleep frame.
    // Free it before the PNG decoder requests its inflate window.
    const uint32_t freeBeforeRelease = ESP.getFreeHeap();
    const uint32_t maxAllocBeforeRelease = ESP.getMaxAllocHeap();
    if (renderer.releaseSdCardFontForLowMemory(SETTINGS.getReaderFontId())) {
      LOG_DBG("SLP", "Released reader font cache for PNG overlay: free=%lu->%" PRIu32 " maxAlloc=%lu->%" PRIu32,
              freeBeforeRelease, ESP.getFreeHeap(), maxAllocBeforeRelease, ESP.getMaxAllocHeap());
    }

    constexpr size_t MIN_FREE_HEAP = 60 * 1024;  // PNG decoder ~44 KB + overhead
    if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
      LOG_ERR("SLP", "Not enough heap for PNG overlay decoder: %" PRIu32 " free, need %u for %s", ESP.getFreeHeap(),
              static_cast<unsigned>(MIN_FREE_HEAP), filename.c_str());
      return OverlayDrawResult::Failed;
    }

    // Decodes the whole file once in the current render mode.
    PngOverlayCtx ctx{};
    bool geometryReady = false;
    const auto drawPass = [&](const char* label) -> bool {
      FsFile file;
      if (!Storage.openFileForRead("SLP", filename, file)) {
        LOG_ERR("SLP", "PNG %s open failed for %s", label, filename.c_str());
        return false;
      }
      PngRowDecoder png;
      bool ok = png.openFile(file);
      if (ok && png.bitDepth() > 8) {
        LOG_ERR("SLP", "16-bit PNG overlays are not supported: %s", filename.c_str());
        ok = false;
      }
      if (ok && !geometryReady) {
        const int srcW = static_cast<int>(png.width()), srcH = static_cast<int>(png.height());
        float yScale = 1.0f;
        int dstW = srcW, dstH = srcH;
        if (srcW > pageWidth || srcH > pageHeight) {
          const float scaleX = (float)pageWidth / srcW, scaleY = (float)pageHeight / srcH;
          const float scale = (scaleX < scaleY) ? scaleX : scaleY;
          dstW = (int)(srcW * scale);
          dstH = (int)(srcH * scale);
          yScale = (float)dstH / srcH;
        }
        ctx.renderer = &renderer;
        ctx.screenW = pageWidth;
        ctx.screenH = pageHeight;
        ctx.srcWidth = srcW;
        ctx.dstWidth = dstW;
        ctx.dstX = (pageWidth - dstW) / 2;
        ctx.dstY = (pageHeight - dstH) / 2;
        ctx.yScale = yScale;
        geometryReady = true;
      }
      ok = ok && png.begin();
      ctx.lastDstY = -1;
      for (uint32_t y = 0; ok && y < png.height(); ++y) {
        const uint8_t* row = png.nextRow();
        if (!row) {
          ok = false;
          break;
        }
        pngOverlayDrawRow(&ctx, png, static_cast<int>(y), row);
      }
      file.close();
      if (!ok) LOG_ERR("SLP", "PNG %s decode failed for %s", label, filename.c_str());
      return ok;
    };

    // Night Mode: turn the page itself into its negative and send it as is, so
    // the picture keeps its own colors and can use the gray pass below.
    const bool nightPage = display.isInverted();
    if (nightPage) {
      display.setInverted(false);
      renderer.invertScreen();
    }

    LOG_INF("SLP", "Drawing PNG overlay: %s", filename.c_str());
    if (!drawPass("overlay")) {
      if (nightPage) {  // the next candidate expects the page as it was
        renderer.invertScreen();
        display.setInverted(true);
      }
      return OverlayDrawResult::Failed;
    }

    if (!renderer.supportsAbsoluteGrayscale()) return OverlayDrawResult::Drawn;
    // A separate gray base after the polarity change would refresh twice.
    if (nightPage && !renderer.supportsDirectGrayscale()) return OverlayDrawResult::Drawn;
    if (!(renderer.supportsDirectGrayscale() ? renderer.displayDirectGrayscaleBase()
                                             : renderer.displayAbsoluteGrayscaleBase())) {
      return OverlayDrawResult::Drawn;
    }

    // Absolute gray planes preserve the reader page underneath transparent PNG
    // pixels while rewriting each opaque pixel at its exact four-level tone.
    bool lsbCopied = false;
    const auto grayscaleFallback = [&]() {
      renderer.setRenderMode(GfxRenderer::BW);
      if (lsbCopied) {
        renderer.clearScreen();
        pngOverlayFallbackMustUseDefault = true;
      }
      return lsbCopied ? OverlayDrawResult::Failed : OverlayDrawResult::Drawn;
    };
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      renderer.setRenderMode(mode);
      if (!drawPass("grayscale")) return grayscaleFallback();
      if (mode == GfxRenderer::GRAYSCALE_LSB) {
        renderer.copyGrayscaleLsbBuffers();
        lsbCopied = true;
      } else {
        renderer.copyGrayscaleMsbBuffers();
      }
    }
    renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
    renderer.setRenderMode(GfxRenderer::BW);
    pngOverlayGrayscaleDisplayed = true;
    return OverlayDrawResult::Drawn;
  };

  bool overlayDrawn = false;
  bool overlayCandidateFailed = false;
  SleepImageSelection selection;
  auto trySelectedOverlay = [&](const SleepImageSelection& image) {
    LOG_INF("SLP", "Selected overlay image: %s", image.path.c_str());
    const OverlayDrawResult result = image.isPng ? tryDrawPngOverlay(image.path) : tryDrawOverlay(image.path);
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  };

  if (selectPinnedSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }

  // Page Overlay can mix PNGs and BMPs. PNG decoding needs a sizeable
  // temporary buffer while the reader page is still resident, so an otherwise
  // valid PNG can fail on C3 devices. Try another folder image before using
  // the root/default fallback: use BMP-only after a PNG failure, or validate
  // BMP headers after a failed BMP selection.
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault && overlayCandidateFailed && !selection.path.empty() &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection,
                             /*validateBmpHeaders=*/!selection.isPng,
                             /*bmpOnly=*/selection.isPng)) {
    trySelectedOverlay(selection);
  }

  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawOverlay("/sleep.bmp");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawPngOverlay("/sleep.png");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }

  if (!overlayDrawn) {
    if (overlayCandidateFailed) {
      LOG_ERR("SLP", "Overlay image was found but could not be drawn; falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    if (!backgroundAvailable) {
      LOG_DBG("SLP", "No overlay image or current screen snapshot available, falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    LOG_DBG("SLP", "No overlay image found, displaying background without overlay");
  }

  renderer.setOrientation(savedOrientation);
  if (pngOverlayGrayscaleDisplayed) return;
  // The grayscale re-render has no mask for the overlay image. If an overlay was
  // drawn, keep the composited BW frame intact instead of painting page glyphs
  // over the sleep image. Night Mode shows no gray here, so skip the redraws.
  const bool shouldRunGrayscalePass = shouldUseReaderPageBackground && backgroundSupportsGrayscale && !overlayDrawn &&
                                      !display.isInverted() &&
                                      (backgroundWasRebuilt || (overlayBackgroundBufferStored && !path.empty()));
  if (!shouldRunGrayscalePass) {
    refreshSleepFrame(renderer);
    return;
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);

  if (!renderer.storeBwBuffer()) {
    LOG_ERR("SLP", "Overlay: failed to store BW buffer for grayscale pass");
    return;
  }

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale LSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleLsbBuffers();

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale MSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.restoreBwBuffer();
}
