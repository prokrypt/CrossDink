#ifdef SIMULATOR

#include "SimulatorSmokeTest.h"

#include <Epub.h>
#include <Epub/blocks/ImageBlock.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Logging.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#if CROSSDINK_SCALABLE_FONTS
#include <Epub/parsers/ChapterHtmlSlimParser.h>
#include <HalScalableFont.h>

#include <fstream>

#include "FontInstaller.h"
#include "TtfRenderProfileStore.h"
#include "util/WordSelectNavigator.h"
#endif
#include <memory>
#include <span>
#include <vector>

#include "CrossPointSettings.h"
#include "DeviceCapabilities.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "SettingsList.h"
#include "activities/ActivityManager.h"
#include "activities/home/RecentBookProgress.h"
#include "activities/reader/BookLoadingFeedback.h"
#include "activities/reader/BookReadingStats.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/EpubReaderDrawerActivity.h"
#include "activities/reader/ReaderButtonShortcuts.h"
#include "activities/reader/ReaderExitSave.h"
#include "activities/reader/ReaderFontLoading.h"
#include "activities/reader/ReaderOptionsActivity.h"
#include "activities/reader/ReaderUtils.h"
#include "activities/reader/ReadingStatsUtils.h"
#include "activities/settings/QuickActionsActivity.h"
#include "activities/util/FrontlightPanelActivity.h"
#include "components/TouchHeaderBackButton.h"
#include "components/UITheme.h"
#include "simulator/SimulatorHomeKeyInput.h"
#include "util/ButtonShortcutController.h"

extern ActivityManager activityManager;
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

// Use a detached reader so these boundary checks cannot race its render task.
struct EpubReaderCompletionSmokeTest {
  static bool readingPace(EpubReaderActivity& reader) {
    for (const uint32_t sample : {20U, 40U}) {
      reader.stats.setAverageForwardPageMillis(30000);
      reader.stats.paceSampleCount = 100;
      reader.sessionStartPaceMillis = 30000;
      reader.sessionStartPaceSampleCount = 100;
      reader.sessionPaceSampleSeconds = 0;
      reader.sessionPaceSampleCount = 0;
      reader.paceSampleWarmupPending = true;
      reader.recordForwardPagePaceSample(sample, "pace_smoke_warmup");
      reader.recordForwardPagePaceSample(1, "pace_smoke_fast");
      reader.recordForwardPagePaceSample(SETTINGS.getReadingIdleTimeThresholdSeconds() + 1, "pace_smoke_idle");
      if (reader.sessionPaceSampleCount != 0 || reader.stats.paceSampleCount != 100) return false;
      for (uint16_t count = 1; count <= 12; ++count) {
        reader.recordForwardPagePaceSample(sample, "pace_smoke");
        const uint32_t expected = count < 10 ? 30000 + (static_cast<int>(sample) - 30) * 100 * count : sample * 1000;
        float seconds = 0;
        const char* source = nullptr;
        uint16_t samples = 0;
        if (!reader.getTimeLeftPaceSeconds(seconds, source, samples) || samples != count ||
            static_cast<uint32_t>(seconds * 1000.0f + 0.5f) != expected ||
            reader.stats.averageForwardPageMillis() != expected)
          return false;
      }
    }
    reader.resetReadingPaceData();
    float seconds = 0;
    const char* source = nullptr;
    uint16_t samples = 0;
    if (reader.stats.averageForwardPageMillis() != 0 || reader.getTimeLeftPaceSeconds(seconds, source, samples))
      return false;
    reader.recordForwardPagePaceSample(30, "pace_smoke_reset_warmup");
    for (int i = 0; i < 3; ++i) reader.recordForwardPagePaceSample(30, "pace_smoke_reset_sample");
    if (!reader.getTimeLeftPaceSeconds(seconds, source, samples) || seconds != 30.0f) return false;
    reader.recordForwardPagePaceSample(28, "pace_smoke_fraction");
    if (!reader.getTimeLeftPaceSeconds(seconds, source, samples) || seconds != 29.5f ||
        reader.stats.averageForwardPageMillis() != 29500)
      return false;
    LOG_INF("SMOKE", "EPUB reading pace: filters, gradual handover, persisted pace and reset passed");
    return true;
  }
  static bool run(EpubReaderActivity& active) {
    auto reader = std::make_unique<EpubReaderActivity>(renderer, mappedInputManager, nullptr,
                                                       EpubReaderActivity::BookReaderSettingsData{}, 1);
    if (!readingPace(*reader)) return false;
    reader->epub = active.epub;
    const int spineCount = reader->epub->getSpineItemsCount();
    if (spineCount <= 0) return false;

    if (reader->epub->hasStablePageNumbers()) {
      reader->section = std::make_unique<Section>(reader->epub, 0, renderer, "_eta_smoke");
      const auto spec = SETTINGS.readerRenderSpec(160, 200, EpubRenderMode::CrossDinkDefault);
      if (!reader->section->startBuild(spec)) return false;
      while (reader->section->pageCount < 5 && !reader->section->isBuildComplete()) {
        if (!reader->section->buildSomeMore(1)) return false;
      }
      if (!reader->section->isBuilding() || reader->section->pageCount < 5) return false;
      reader->section->currentPage = 0;
      reader->statsTrackingActive = false;
      reader->refreshStableTextProgress();
      if (!reader->hasStableTextPosition) return false;
      // An established book estimate survives a new session's text-pace warmup,
      // even before this incremental chapter supplies a usable page density.
      reader->lastBookTimeLeftSeconds = 1800;
      uint32_t retained = 0;
      if (!reader->estimateTimeLeftSeconds(true, retained) || retained != 1800) return false;
      char retainedLabel[24] = {};
      char expectedLabel[24] = {};
      formatCompactReadingDuration(1800, expectedLabel, sizeof(expectedLabel));
      if (!reader->formatTimeLeftLabel(retainedLabel, sizeof(retainedLabel), true) ||
          std::strcmp(retainedLabel, expectedLabel))
        return false;
      reader->refreshCachedTimeLeftEstimate();
      if (reader->stats.estimatedTimeLeftSeconds != 1800) return false;
      const double start = reader->stableTextPosition;
      reader->paceSampleWarmupPending = false;
      for (int page = 1; page <= 3; ++page) {
        reader->pageShownAtMs = millis() - 10000UL;
        reader->pageTurn(true, "stable_eta_smoke");
        if (reader->pendingStableReadSeconds != 10 || reader->section->currentPage != page) return false;
        reader->refreshStableTextProgress();
        if (page < 3 && (!reader->estimateTimeLeftSeconds(true, retained) || retained != 1800)) return false;
      }
      uint32_t actual = 0;
      const double distance = reader->stableTextPosition - start;
      if (distance <= 0) return false;
      const uint32_t expected =
          static_cast<uint32_t>((reader->stableTextTotal - reader->stableTextPosition) * 30.0 / distance + 0.5);
      if (!reader->estimateTimeLeftSeconds(true, actual) || actual != expected) return false;
      reader->section->suspendBuild();
      reader->refreshStableTextProgress();
      uint32_t suspended = 0;
      if (!reader->hasStableTextPosition || !reader->estimateTimeLeftSeconds(true, suspended) || suspended != actual)
        return false;
      reader->section.reset();
      reader->hasStableTextPosition = false;
      if (!reader->estimateTimeLeftSeconds(true, retained) || retained != actual) return false;
      reader->refreshCachedTimeLeftEstimate();
      if (reader->stats.estimatedTimeLeftSeconds != actual) return false;
      if (reader->estimateTimeLeftSeconds(false, retained)) return false;  // Never use book ETA as chapter ETA.
      reader->resetReadingPaceData();
      if (reader->estimateTimeLeftSeconds(true, retained)) return false;
      reader->stableReadingPace = {};
      reader->statsTrackingActive = true;
      if (!readingPace(*reader)) return false;
      LOG_INF("SMOKE",
              "Stable book ETA: retained warmup, fresh handover, missing chapter, saved fallback and reset passed");
    }

    // Exercise the real ETA path with a chapter count that changes 40 -> 100
    // between its first two pages. Established book density must survive both
    // the chapter switch and refresh; historical time cannot override measured pace.
    if (spineCount > 1) {
      reader->section = std::make_unique<Section>(reader->epub, 0, renderer);
      const uint32_t bytes = reader->epub->getCumulativeSpineItemSize(0);
      if (bytes == 0) return false;
      reader->bookPageEstimate.observe(spineCount, bytes, 100, 100, 32, true);
      reader->section->pageCount = 40;
      reader->section->currentPage = 0;
      reader->refreshBookPageEstimate();
      uint32_t first = 0;
      if (!reader->estimateTimeLeftSeconds(true, first)) return false;
      // Without a retained value, usable page pace bridges text-pace warmup.
      reader->lastBookTimeLeftSeconds = 0;
      reader->hasStableTextPosition = true;
      reader->stableTextSpine = reader->currentSpineIndex;
      reader->stableTextPage = reader->section->currentPage;
      reader->stableTextTotal = 200000;
      reader->stableTextPosition = 100000;
      uint32_t provisional = 0;
      if (!reader->estimateTimeLeftSeconds(true, provisional) || provisional != first) return false;
      reader->hasStableTextPosition = false;
      reader->section->pageCount = 100;
      reader->section->currentPage = 1;
      reader->refreshBookPageEstimate();
      uint32_t second = 0;
      if (!reader->estimateTimeLeftSeconds(true, second) || second > first || first - second > 31) return false;
      char label[24] = {};
      if (!reader->formatTimeLeftLabel(label, sizeof(label), true) || !label[0]) return false;
      // Stable distance and pace must override both chapter estimates and
      // accumulated historical time (which may include rereading).
      reader->hasStableTextPosition = true;
      reader->stableTextSpine = reader->currentSpineIndex;
      reader->stableTextPage = reader->section->currentPage;
      reader->stableTextTotal = 200000;
      reader->stableTextPosition = 100000;
      reader->stableReadingPace.record(30, 1000);
      reader->stableReadingPace.record(30, 1000);
      reader->stableReadingPace.record(30, 1000);
      reader->stats.totalReadingSeconds = 100000;
      uint32_t stableSeconds = 0;
      if (!reader->estimateTimeLeftSeconds(true, stableSeconds) || stableSeconds != 3000) return false;
      reader->section->pageCount = 400;
      reader->refreshBookPageEstimate();
      uint32_t revisedSeconds = 0;
      if (!reader->estimateTimeLeftSeconds(true, revisedSeconds) || revisedSeconds != stableSeconds) return false;
      reader->stableTextPosition += 1000;
      reader->stableReadingPace.record(30, 1000);
      if (!reader->estimateTimeLeftSeconds(true, revisedSeconds) || revisedSeconds != 2970) return false;
      reader->hasStableTextPosition = false;
      // Once the final section is indexed, its known remaining pages take
      // precedence even when there is no session density to extrapolate from.
      reader->statsTrackingActive = false;
      reader->currentSpineIndex = spineCount - 1;
      reader->bookPageEstimate = {};
      reader->section->pageCount = 3;
      reader->section->currentPage = 2;
      uint32_t finalSeconds = 0;
      if (!reader->estimateTimeLeftSeconds(true, finalSeconds) || finalSeconds != 30) return false;
      reader->statsTrackingActive = true;
      reader->stats.totalReadingSeconds = 0;
      reader->currentSpineIndex = 0;
      reader->prepareCurrentSectionForRelayout();
      if (reader->bookPageEstimate.pagesPerByte() != 0) return false;
      reader->section.reset();
      // Deleting book stats must clear both display fallback and text pace.
      reader->resetCurrentBookStatsAfterDelete();
      uint32_t deletedSeconds = 0;
      if (reader->estimateTimeLeftSeconds(true, deletedSeconds) ||
          reader->stableReadingPace.estimate(1000, deletedSeconds))
        return false;
      reader->pendingRelayoutReposition = false;
      reader->nextPageNumber = 0;
      LOG_INF("SMOKE", "Book time-left: chapter opening, revised count, stable pace, final page and relayout passed");
    }

    // Both shortcut entry points must tolerate a chapter that has not loaded yet.
    for (const auto action :
         {CrossPointSettings::SHORT_PWRBTN::PAGE_TURN, CrossPointSettings::SHORT_PWRBTN::PREVIOUS_PAGE}) {
      reader->handleShortcutAction(action);
      reader->handleShortcutAction(static_cast<uint8_t>(action));
      if (reader->section || reader->currentSpineIndex != 0) return false;
    }
    reader->pageTurn(true, "auto");
    reader->pageTurn(false, "test");

    // Previous-page shortcuts on the plain end screen return to the final page.
    for (const bool homeButton : {false, true}) {
      reader->currentSpineIndex = spineCount;
      reader->pendingPageJump = 0;
      if (homeButton) {
        reader->handleShortcutAction(static_cast<uint8_t>(CrossPointSettings::SHORT_PWRBTN::PREVIOUS_PAGE));
      } else {
        reader->handleShortcutAction(CrossPointSettings::SHORT_PWRBTN::PREVIOUS_PAGE);
      }
      if (reader->currentSpineIndex != spineCount - 1 || reader->nextPageNumber != 0 ||
          reader->pendingPageJump != std::numeric_limits<uint16_t>::max())
        return false;
    }
    reader->currentSpineIndex = spineCount;
    reader->handleShortcutAction(CrossPointSettings::SHORT_PWRBTN::PAGE_TURN);
    LOG_INF("SMOKE", "EPUB completion shortcuts: missing chapter and end-screen return passed");
    return true;
  }
};

namespace {

enum class SmokeStep : uint8_t {
  Start,
  Home,
  FileBrowser,
  FileBrowserSettings,
  Library,
  Settings,
  SideButtons,
  ReaderOptions,
  ReaderMenu,
  Sleep,
  Reader,
  ReaderInput,
  CompletionReturnedHome,
  CompletionReaderRestored,
  CarouselHome,
  Done,
};

class SimulatorSmokeTest {
 public:
  void tick() {
    if (!enabled()) return;

    try {
      tickImpl();
    } catch (const std::exception& e) {
      fail("Unhandled exception: %s", e.what());
    } catch (...) {
      fail("Unhandled non-standard exception");
    }
  }

 private:
  enum class ScriptActionType : uint8_t {
    Press,
    Release,
    HomeTap,
    HomeLongPress,
    ConfigureHomeButtonPowerLock,
    WaitForPowerLongPress,
    AssertHomeButtonDisabled,
    AssertHomeButtonEnabled,
    AssertTouchscreenDisabled,
    AssertTouchscreenEnabled,
    AssertTtfProfileNative,
    OpenSmokeBook,
    DisableReaderTouch,
    EnableReaderTouch,
    TouchDown,
    TouchMove,
    TouchRelease,
    AssertActivity,
    Render
  };

  struct ScriptAction {
    ScriptActionType type;
    MappedInputManager::Button button;
    const char* label;
    int settleFrames;
    int x;
    int y;
    // y counts from the top of the open light drawer's handle (see lightDrawer()).
    bool fromLightDrawerHandle = false;
  };

  SmokeStep step = SmokeStep::Start;
  int settleFrames = 0;
  const char* activeStepName = nullptr;
  std::vector<ScriptAction> inputScript;
  size_t scriptIndex = 0;
  unsigned libraryRefreshPass = 0;
  uint16_t libraryBaselineBooks = 0;
  SmokeStep inputCompletionStep = SmokeStep::Done;
  unsigned carouselCachePass = 0;
  std::filesystem::file_time_type carouselCacheWrittenAt;
  std::filesystem::file_time_type carouselSecondWrittenAt;
  uint64_t carouselCacheHash = 0;
  uint64_t carouselScreenHash = 0;

  static bool enabled() { return std::getenv("CROSSDINK_SIMULATOR_SMOKE_TEST") != nullptr; }

  static int pageTurnCount() {
    const char* raw = std::getenv("CROSSDINK_SIMULATOR_SMOKE_PAGE_TURNS");
    if (raw == nullptr || raw[0] == '\0') {
      return 2;
    }
    return std::max(0, std::atoi(raw));
  }

  static bool landscapeReaderRequested() {
    const char* raw = std::getenv("CROSSDINK_SIMULATOR_SMOKE_LANDSCAPE_READER");
    return raw != nullptr && raw[0] != '\0' && raw[0] != '0';
  }

  static void applyRequestedTheme() {
    const char* raw = std::getenv("CROSSDINK_SIMULATOR_SMOKE_THEME");
    if (raw == nullptr || raw[0] == '\0') {
      return;
    }

    const int theme = std::atoi(raw);
    if (theme < 0 || theme >= CrossPointSettings::UI_THEME_COUNT) {
      fail("Invalid smoke test theme index: %d", theme);
    }

    SETTINGS.uiTheme = static_cast<uint8_t>(theme);
    UITheme::getInstance().reload();
    LOG_INF("SMOKE", "Using theme index %d", theme);
  }

  static void verifyMixedPageGestures() {
#if CROSSDINK_APP_CAP_TOUCH
    if (!gpio.hasTouch()) return;
    const uint8_t savedNext = SETTINGS.pageTurnGesture;
    const uint8_t savedPrevious = SETTINGS.previousPageGesture;
    const int width = renderer.getScreenWidth();
    const int y = renderer.getScreenHeight() / 2;
    mappedInputManager.setReaderMode(true);
    for (uint8_t next = 0; next < CrossPointSettings::PAGE_TURN_GESTURE_COUNT; ++next) {
      for (uint8_t previous = 0; previous < CrossPointSettings::PAGE_TURN_GESTURE_COUNT; ++previous) {
        SETTINGS.pageTurnGesture = next;
        SETTINGS.previousPageGesture = previous;
        const bool inverted = next == CrossPointSettings::INVERTED_TAP || previous == CrossPointSettings::INVERTED_TAP;
        const bool nextTap = next == CrossPointSettings::TAP_AND_SWIPE || next == CrossPointSettings::TAP_ONLY ||
                             next == CrossPointSettings::INVERTED_TAP;
        const bool previousTap = previous == CrossPointSettings::TAP_AND_SWIPE ||
                                 previous == CrossPointSettings::TAP_ONLY ||
                                 previous == CrossPointSettings::INVERTED_TAP;
        for (const int x : {0, width / 3 - 1, width / 3, width * 2 / 3 - 1, width * 2 / 3, width - 1}) {
          mappedInputManager.simulatorInjectTouchDown(x, y);
          mappedInputManager.simulatorInjectTouchRelease(x, y);
          const auto result = ReaderUtils::detectTouchPageTurn(renderer, mappedInputManager);
          const bool nextZone = inverted ? x < width * 2 / 3 : x >= width / 3;
          const bool expectedNext = nextTap && (!previousTap || nextZone);
          const bool expectedPrevious = previousTap && (!nextTap || !nextZone);
          if (!result.tapped || result.next != expectedNext || result.prev != expectedPrevious) {
            fail("Mixed page tap mismatch: next=%u previous=%u x=%d", next, previous, x);
          }
          mappedInputManager.simulatorClearInputFrame();
        }
        for (const bool right : {false, true}) {
          const int startX = right ? 1 : width - 2;
          const int endX = right ? width - 2 : 1;
          mappedInputManager.simulatorInjectTouchDown(startX, y);
          mappedInputManager.simulatorInjectTouchMove(endX, y);
          mappedInputManager.simulatorInjectTouchRelease(endX, y);
          const auto result = ReaderUtils::detectTouchPageTurn(renderer, mappedInputManager);
          const uint8_t mode = right ? previous : next;
          const bool expected = (mode == CrossPointSettings::TAP_AND_SWIPE || mode == CrossPointSettings::SWIPE_ONLY);
          if (result.next != (!right && expected) || result.prev != (right && expected) ||
              (right && !expected && mappedInputManager.wasReleased(MappedInputManager::Button::Back))) {
            fail("Mixed page swipe mismatch: next=%u previous=%u right=%d", next, previous, right);
          }
          mappedInputManager.simulatorClearInputFrame();
        }
      }
    }
    SETTINGS.pageTurnGesture = savedNext;
    SETTINGS.previousPageGesture = savedPrevious;
    mappedInputManager.setReaderMode(false);
    LOG_INF("SMOKE", "All 25 mixed page gesture combinations passed");
#endif
  }

  static void verifyReaderControlsSettings() {
    const auto& base = getBaseSettingsList();
    if (base.size() > BASE_SETTINGS_CAPACITY || base.capacity() < BASE_SETTINGS_CAPACITY) {
      fail("Base settings allocation mismatch: size=%zu capacity=%zu", base.size(), base.capacity());
    }
    const auto all = getSettingsList();
    const auto gestures = buildControlsTapsGesturesSettingsList(all);
    if (gpio.hasTouch()) {
      if (std::any_of(gestures.begin(), gestures.end(),
                      [](const SettingInfo& s) { return s.nameId == StrId::STR_TOUCH_READER_CONTROLS; })) {
        fail("Retired Touch Reader Controls toggle still listed");
      }
      if (gestures.size() < 3 || gestures[0].nameId != StrId::STR_NEXT_PAGE ||
          gestures[1].nameId != StrId::STR_PREV_PAGE || gestures[0].enumValues != gestures[1].enumValues) {
        fail("Page gesture settings order/options mismatch");
      }
      if (gestures[2].nameId != StrId::STR_WORD_HOLD_ACTION) fail("Long-press text setting order mismatch");
      if (gpio.supportsMultiTouch() && (gestures.size() < 5 || gestures[4].nameId != StrId::STR_TWO_FINGER_ROTATION)) {
        fail("Two-finger rotation gesture setting order mismatch");
      }
      const size_t statusIndex = gpio.supportsMultiTouch() ? 5 : 3;
      if (gestures.size() <= statusIndex || gestures[statusIndex].nameId != StrId::STR_TAP_HIDE_STATUS_BAR) {
        fail("Status bar gesture setting order mismatch");
      }
    } else if (!gestures.empty()) {
      fail("Touch gestures exposed on a button-only device");
    }
    const auto device = buildSystemDeviceSettingsList(all);
    if (device.size() < 3 || device[1].nameId != StrId::STR_TIME_TO_SLEEP ||
        device[2].nameId != StrId::STR_CUSTOM_BOOTSCREEN) {
      fail("Custom bootscreen setting order mismatch");
    }
    JsonDocument original;
    SETTINGS.toJson(original);
    for (uint8_t mode = 0; mode <= CrossPointSettings::PAGE_TURN_GESTURE_DISABLED; ++mode) {
      JsonDocument legacy;
      legacy["pageTurnGesture"] = mode;
      SETTINGS.fromJson(legacy.as<JsonVariantConst>());
      if (SETTINGS.pageTurnGesture != mode || SETTINGS.previousPageGesture != mode) {
        fail("Legacy page gesture migration mismatch");
      }
    }
    constexpr uint8_t importedGestures[] = {CrossPointSettings::TAP_AND_SWIPE, CrossPointSettings::TAP_ONLY,
                                            CrossPointSettings::SWIPE_ONLY, CrossPointSettings::INVERTED_TAP};
    for (uint8_t mode = 0; mode < 4; ++mode) {
      JsonDocument crosspoint;
      crosspoint["touchReaderControls"] = mode;
      crosspoint["disableReaderTouchscreen"] = 1;
      SETTINGS.fromJson(crosspoint.as<JsonVariantConst>(), true);
      if (SETTINGS.disableReaderTouchscreen || SETTINGS.pageTurnGesture != importedGestures[mode] ||
          SETTINGS.previousPageGesture != importedGestures[mode]) {
        fail("CrossPoint touch settings migration mismatch");
      }
      JsonDocument migrated;
      SETTINGS.toJson(migrated);
      SETTINGS.disableReaderTouchscreen = 1;
      SETTINGS.pageTurnGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
      SETTINGS.previousPageGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
      SETTINGS.fromJson(migrated.as<JsonVariantConst>());
      if (SETTINGS.disableReaderTouchscreen || SETTINGS.pageTurnGesture != importedGestures[mode] ||
          SETTINGS.previousPageGesture != importedGestures[mode]) {
        fail("Migrated CrossPoint touch settings did not survive reload");
      }
    }
    // The namespaced file must preserve intentional locks, including older files without gesture keys.
    JsonDocument locked;
    locked["touchReaderControls"] = 1;
    locked["disableReaderTouchscreen"] = 1;
    SETTINGS.fromJson(locked.as<JsonVariantConst>());
    if (!SETTINGS.disableReaderTouchscreen) fail("CrossDink touch lock was lost");
    locked["pageTurnGesture"] = CrossPointSettings::TAP_ONLY;
    locked["previousPageGesture"] = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    SETTINGS.fromJson(locked.as<JsonVariantConst>(), true);
    if (!SETTINGS.disableReaderTouchscreen || SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY ||
        SETTINGS.previousPageGesture != CrossPointSettings::PAGE_TURN_GESTURE_DISABLED) {
      fail("Legacy CrossDink gesture settings were treated as CrossPoint");
    }
    SETTINGS.previousPageGesture = CrossPointSettings::SWIPE_ONLY;
    SETTINGS.pageTurnGesture = CrossPointSettings::TAP_ONLY;
    SETTINGS.customBootscreenEnabled = 0;
    SETTINGS.tapToHideStatusBar = 0;
    JsonDocument saved;
    SETTINGS.toJson(saved);
    SETTINGS.previousPageGesture = CrossPointSettings::TAP_AND_SWIPE;
    SETTINGS.customBootscreenEnabled = 1;
    SETTINGS.tapToHideStatusBar = 1;
    SETTINGS.fromJson(saved.as<JsonVariantConst>());
    if (SETTINGS.previousPageGesture != CrossPointSettings::SWIPE_ONLY ||
        SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY || SETTINGS.customBootscreenEnabled ||
        SETTINGS.tapToHideStatusBar) {
      fail("Reader controls settings round-trip mismatch");
    }
    constexpr char CROSSDINK_SETTINGS_FILE_BAK[] = "/.crossdink/settings.json.bak";
    constexpr char LEGACY_SETTINGS_FILE_JSON[] = "/.crosspoint/settings.json";
    const char* const crossDinkSettingsPath = CrossPointSettings::getFilePath();
    const bool hadCrossDinkSettings = Storage.exists(crossDinkSettingsPath);
    const String savedCrossDinkSettings = hadCrossDinkSettings ? Storage.readFile(crossDinkSettingsPath) : String();
    const bool hadCrossDinkSettingsBackup = Storage.exists(CROSSDINK_SETTINGS_FILE_BAK);
    const String savedCrossDinkSettingsBackup =
        hadCrossDinkSettingsBackup ? Storage.readFile(CROSSDINK_SETTINGS_FILE_BAK) : String();
    const bool hadLegacySettings = Storage.exists(LEGACY_SETTINGS_FILE_JSON);
    const String savedLegacySettings = hadLegacySettings ? Storage.readFile(LEGACY_SETTINGS_FILE_JSON) : String();

    JsonDocument crossDinkSettings;
    crossDinkSettings["pageTurnGesture"] = CrossPointSettings::TAP_ONLY;
    crossDinkSettings["previousPageGesture"] = CrossPointSettings::SWIPE_ONLY;
    crossDinkSettings["disableReaderTouchscreen"] = 0;
    String crossDinkJson;
    serializeJson(crossDinkSettings, crossDinkJson);

    JsonDocument crossPointSettings;
    crossPointSettings["touchReaderControls"] = 2;
    crossPointSettings["disableReaderTouchscreen"] = 1;
    String crossPointJson;
    serializeJson(crossPointSettings, crossPointJson);

    if (!Storage.writeFile(crossDinkSettingsPath, crossDinkJson) ||
        !Storage.writeFile(LEGACY_SETTINGS_FILE_JSON, crossPointJson)) {
      fail("Could not write settings migration test fixture");
    }
    SETTINGS.disableReaderTouchscreen = 1;
    SETTINGS.pageTurnGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    SETTINGS.previousPageGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    if (!SETTINGS.loadFromFile() || SETTINGS.disableReaderTouchscreen ||
        SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY ||
        SETTINGS.previousPageGesture != CrossPointSettings::SWIPE_ONLY) {
      fail("CrossDink settings file did not take precedence over CrossPoint settings");
    }

    // A corrupt CrossDink file still blocks the foreign fallback. It is safer
    // to leave settings unchanged than to silently import CrossPoint values.
    // Saves keep a .bak copy that a corrupt file falls back to; drop it here.
    if (Storage.exists(CROSSDINK_SETTINGS_FILE_BAK)) Storage.remove(CROSSDINK_SETTINGS_FILE_BAK);
    if (!Storage.writeFile(crossDinkSettingsPath, "{")) fail("Could not corrupt CrossDink settings test fixture");
    if (SETTINGS.loadFromFile() || SETTINGS.disableReaderTouchscreen ||
        SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY ||
        SETTINGS.previousPageGesture != CrossPointSettings::SWIPE_ONLY) {
      fail("Corrupt CrossDink settings fell through to CrossPoint settings");
    }

    // An interrupted atomic replacement leaves the CrossDink backup as the
    // sole namespaced file. Recover it before considering CrossPoint's file.
    if (!Storage.writeFile(CROSSDINK_SETTINGS_FILE_BAK, crossDinkJson) || !Storage.remove(crossDinkSettingsPath)) {
      fail("Could not create interrupted CrossDink settings fixture");
    }
    SETTINGS.disableReaderTouchscreen = 1;
    SETTINGS.pageTurnGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    SETTINGS.previousPageGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    if (!SETTINGS.loadFromFile() || SETTINGS.disableReaderTouchscreen ||
        SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY ||
        SETTINGS.previousPageGesture != CrossPointSettings::SWIPE_ONLY || !Storage.exists(crossDinkSettingsPath)) {
      fail("Interrupted CrossDink settings save did not recover before CrossPoint import");
    }

    // A save torn mid-write: settings.json is garbage, the .bak copy written first is whole.
    if (!Storage.writeFile(CROSSDINK_SETTINGS_FILE_BAK, crossDinkJson) ||
        !Storage.writeFile(crossDinkSettingsPath, "{\"touchRead")) {
      fail("Could not create torn CrossDink settings fixture");
    }
    SETTINGS.pageTurnGesture = CrossPointSettings::PAGE_TURN_GESTURE_DISABLED;
    if (!SETTINGS.loadFromFile() || SETTINGS.pageTurnGesture != CrossPointSettings::TAP_ONLY) {
      fail("Torn CrossDink settings.json did not fall back to its .bak copy");
    }

    // New-reader defaults need a card with no settings file at all: a saved file keeps its
    // choices, and a key it lacks loads as the member initializer.
    const uint8_t savedSleepScreen = SETTINGS.sleepScreen;
    const uint8_t savedBrightness = SETTINGS.frontlightBrightness;
    const uint8_t savedLightTimeout = SETTINGS.frontlightTimeout;
    const uint8_t savedHomeDoubleTap = SETTINGS.homeButtonDoubleTapAction;
    if (!Storage.writeFile(crossDinkSettingsPath, crossDinkJson)) fail("Could not write the saved-settings fixture");
    SETTINGS.sleepScreen = CrossPointSettings::DARK;
    if (!SETTINGS.loadFromFile() || SETTINGS.sleepScreen != CrossPointSettings::DARK) {
      fail("New-reader defaults changed a saved settings file");
    }
    for (const char* path : {crossDinkSettingsPath, CROSSDINK_SETTINGS_FILE_BAK, LEGACY_SETTINGS_FILE_JSON}) {
      if (Storage.exists(path) && !Storage.remove(path)) fail("Could not clear settings for the new-reader test");
    }
    SETTINGS.loadFromFile();
    if (SETTINGS.sleepScreen != CrossPointSettings::COVER || SETTINGS.frontlightBrightness != 30 ||
        SETTINGS.getFrontlightTimeoutMs() != 10UL * 60UL * 1000UL ||
        SETTINGS.homeButtonDoubleTapAction != CrossPointSettings::IGNORE) {
      fail("A card without settings did not get the new-reader defaults");
    }
    SETTINGS.sleepScreen = savedSleepScreen;
    SETTINGS.frontlightBrightness = savedBrightness;
    SETTINGS.frontlightTimeout = savedLightTimeout;
    SETTINGS.homeButtonDoubleTapAction = savedHomeDoubleTap;

    if (hadCrossDinkSettings) {
      if (!Storage.writeFile(crossDinkSettingsPath, savedCrossDinkSettings))
        fail("Could not restore CrossDink settings");
    } else if (Storage.exists(crossDinkSettingsPath) && !Storage.remove(crossDinkSettingsPath)) {
      fail("Could not remove CrossDink settings test fixture");
    }
    if (hadCrossDinkSettingsBackup) {
      if (!Storage.writeFile(CROSSDINK_SETTINGS_FILE_BAK, savedCrossDinkSettingsBackup)) {
        fail("Could not restore CrossDink settings backup");
      }
    } else if (Storage.exists(CROSSDINK_SETTINGS_FILE_BAK) && !Storage.remove(CROSSDINK_SETTINGS_FILE_BAK)) {
      fail("Could not remove CrossDink settings backup fixture");
    }
    if (hadLegacySettings) {
      if (!Storage.writeFile(LEGACY_SETTINGS_FILE_JSON, savedLegacySettings)) fail("Could not restore legacy settings");
    } else if (Storage.exists(LEGACY_SETTINGS_FILE_JSON) && !Storage.remove(LEGACY_SETTINGS_FILE_JSON)) {
      fail("Could not remove legacy settings test fixture");
    }

    SETTINGS.librarySortMethod = 3;
    SETTINGS.librarySortDescending = 0;
    SETTINGS.libraryListExpanded = 1;
    SETTINGS.recentBooksView = CrossPointSettings::RECENT_BOOKS_GRID;
    SETTINGS.libraryShowMarkdown = 0;
    SETTINGS.libraryHideFinishedBooks = 1;
    JsonDocument librarySaved;
    SETTINGS.toJson(librarySaved);
    SETTINGS.librarySortMethod = 0;
    SETTINGS.librarySortDescending = 1;
    SETTINGS.libraryListExpanded = 0;
    SETTINGS.recentBooksView = CrossPointSettings::RECENT_BOOKS_LIST;
    SETTINGS.libraryShowMarkdown = 1;
    SETTINGS.libraryHideFinishedBooks = 0;
    SETTINGS.fromJson(librarySaved.as<JsonVariantConst>());
    if (SETTINGS.librarySortMethod != 3 || SETTINGS.librarySortDescending || !SETTINGS.libraryListExpanded ||
        SETTINGS.recentBooksView != CrossPointSettings::RECENT_BOOKS_GRID || SETTINGS.libraryShowMarkdown ||
        !SETTINGS.libraryHideFinishedBooks) {
      fail("Library settings round-trip mismatch");
    }
    librarySaved["librarySortMethod"] = 99;
    librarySaved["libraryShowTxt"] = 2;
    librarySaved["libraryHideFinishedBooks"] = 2;
    librarySaved["recentBooksView"] = 2;
    SETTINGS.fromJson(librarySaved.as<JsonVariantConst>());
    if (SETTINGS.librarySortMethod != 3 || SETTINGS.libraryShowTxt != 1 || !SETTINGS.libraryHideFinishedBooks ||
        SETTINGS.recentBooksView != CrossPointSettings::RECENT_BOOKS_LIST) {
      fail("Invalid Library settings were not rejected");
    }
    librarySaved.remove("recentBooksView");
    SETTINGS.recentBooksView = CrossPointSettings::RECENT_BOOKS_GRID;
    SETTINGS.fromJson(librarySaved.as<JsonVariantConst>());
    if (SETTINGS.recentBooksView != CrossPointSettings::RECENT_BOOKS_LIST)
      fail("Missing Recently Opened view did not default to List");
    SETTINGS.fromJson(original.as<JsonVariantConst>());
  }

  static void verifyUpDownShortcutAvailability() {
    const auto allSettings = getSettingsList();
    const auto sideButtonSettings = buildControlsSideButtonSettingsList(allSettings);
    const bool hasSideButtonChord =
        std::any_of(sideButtonSettings.begin(), sideButtonSettings.end(),
                    [](const SettingInfo& setting) { return setting.nameId == StrId::STR_SIDE_BUTTON_CHORD; });
    if (hasSideButtonChord != deviceSupportsSideButtonChord(gpio)) {
      fail("Side-button chord availability does not match device controls");
    }

    if (QuickActionsActivityTest::isTriggerAvailable(QuickActions::Trigger::UpDown) !=
        deviceSupportsSideButtonChord(gpio)) {
      fail("Quick Actions Up + Down availability does not match device controls");
    }

    const auto chordSetting = std::find_if(allSettings.begin(), allSettings.end(), [](const SettingInfo& setting) {
      return settingKeyIs(setting, "powerChordAction");
    });
    if (chordSetting == allSettings.end()) fail("Power chord setting is missing");
    if (std::find(chordSetting->enumRawValues.begin(), chordSetting->enumRawValues.end(),
                  CrossPointSettings::CHORD_QUICK_ACTIONS) == chordSetting->enumRawValues.end()) {
      fail("Quick Actions is missing from the Power + Up chord setting");
    }
    if (!gpio.hasHomeKey() &&
        std::find(chordSetting->enumRawValues.begin(), chordSetting->enumRawValues.end(),
                  CrossPointSettings::CHORD_TOGGLE_HOME_BUTTON) != chordSetting->enumRawValues.end()) {
      fail("Toggle Home Button is still offered without a Home key");
    }
    if (std::find(chordSetting->enumRawValues.begin(), chordSetting->enumRawValues.end(),
                  CrossPointSettings::CHORD_PREVIOUS_PAGE) == chordSetting->enumRawValues.end()) {
      fail("Previous Page was removed by an unrelated power-button action ID");
    }
    if (!gpio.hasTouch() &&
        std::find(chordSetting->enumRawValues.begin(), chordSetting->enumRawValues.end(),
                  CrossPointSettings::CHORD_TOGGLE_TOUCHSCREEN) != chordSetting->enumRawValues.end()) {
      fail("Toggle Touchscreen is still offered without touch hardware");
    }
    if (!Frontlight.present() &&
        std::find(chordSetting->enumRawValues.begin(), chordSetting->enumRawValues.end(),
                  CrossPointSettings::CHORD_TOGGLE_FRONTLIGHT) != chordSetting->enumRawValues.end()) {
      fail("Toggle Frontlight is still offered without a frontlight");
    }

    const auto hasLibrary = [](const SettingInfo& setting, const ShortcutOptionCatalog catalog) {
      const auto raw = shortcutRawValue(catalog, CrossPointSettings::LIBRARY);
      const auto choice = std::find(setting.enumRawValues.begin(), setting.enumRawValues.end(), raw);
      return choice != setting.enumRawValues.end() &&
             setting.enumValues[static_cast<size_t>(choice - setting.enumRawValues.begin())] == StrId::STR_LIBRARY;
    };
    const auto verifyLibraryChoice = [&](const char* key, const ShortcutOptionCatalog catalog) {
      const auto setting = std::find_if(allSettings.begin(), allSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      if (setting == allSettings.end() || !hasLibrary(*setting, catalog)) {
        fail("Library shortcut is missing or mislabeled in %s", key);
      }
    };
    verifyLibraryChoice("shortPwrBtn", ShortcutOptionCatalog::PowerButton);
    verifyLibraryChoice("longPwrBtn", ShortcutOptionCatalog::PowerButton);
    for (const char* key : {"sideButtonUpShort", "sideButtonUpLong", "sideButtonUpDouble", "sideButtonDownShort",
                            "sideButtonDownLong", "sideButtonDownDouble"}) {
      verifyLibraryChoice(key, ShortcutOptionCatalog::SideButton);
      const auto setting = std::find_if(allSettings.begin(), allSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      for (const auto [action, suffix] :
           {std::pair{CrossPointSettings::SIDE_ROTATE_COUNTERCLOCKWISE, StrId::STR_ROTATE_CCW},
            std::pair{CrossPointSettings::SIDE_ROTATE_CLOCKWISE, StrId::STR_ROTATE_CW},
            std::pair{CrossPointSettings::SIDE_ROTATE_FLIP, StrId::STR_ROTATE_FLIP}}) {
        const auto choice = std::find(setting->enumRawValues.begin(), setting->enumRawValues.end(), action);
        const std::string expected = I18N.get(suffix);
        if (choice == setting->enumRawValues.end() ||
            sideButtonOptionLabel(*setting, static_cast<uint8_t>(choice - setting->enumRawValues.begin())) !=
                expected) {
          fail("Orientation shortcut is missing or mislabeled in %s", key);
        }
      }
    }
    for (uint8_t orientation = 0; orientation < CrossPointSettings::ORIENTATION_COUNT; ++orientation) {
      if (ReaderUtils::flippedOrientation(ReaderUtils::flippedOrientation(orientation)) != orientation ||
          ReaderUtils::flippedOrientation(orientation) !=
              ReaderUtils::rotatedOrientation(ReaderUtils::rotatedOrientation(orientation, true), true)) {
        fail("Flip must turn the screen 180 degrees from every orientation");
      }
    }
    verifyLibraryChoice("powerChordAction", ShortcutOptionCatalog::ButtonChord);
    const auto offers = [&](const char* key, const uint8_t raw) {
      const auto setting = std::find_if(allSettings.begin(), allSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      return setting != allSettings.end() && std::find(setting->enumRawValues.begin(), setting->enumRawValues.end(),
                                                       raw) != setting->enumRawValues.end();
    };
    if (!offers("longPressMenuAction", CrossPointSettings::LONG_MENU_ROTATE_CW) ||
        !offers("longPressBackAction", CrossPointSettings::LONG_MENU_ROTATE_CCW) ||
        !QuickActions::isQuickActionSlotActionAvailable(CrossPointSettings::ROTATE_CW))
      fail("Rotate Page CW/CCW is missing from a shortcut picker");
    if (!offers("longPressMenuAction", CrossPointSettings::LONG_MENU_ZOOM_IMAGE) ||
        !QuickActions::isQuickActionSlotActionAvailable(CrossPointSettings::ZOOM_IMAGE))
      fail("Zoom Image is missing from a shortcut picker");
    if (!offers("longPressMenuAction", CrossPointSettings::LONG_MENU_SEARCH_BOOK) ||
        !QuickActions::isQuickActionSlotActionAvailable(CrossPointSettings::SEARCH_BOOK))
      fail("Search Book is missing from a shortcut picker");
    if (offers("shortPwrBtn", CrossPointSettings::ROTATE_CW) || offers("longPwrBtn", CrossPointSettings::ROTATE_CW) ||
        offers("powerChordAction", CrossPointSettings::CHORD_ROTATE_CW) ||
        offers("shortPwrBtn", CrossPointSettings::ZOOM_IMAGE) || offers("longPwrBtn", CrossPointSettings::ZOOM_IMAGE) ||
        offers("powerChordAction", CrossPointSettings::CHORD_ZOOM_IMAGE) ||
        offers("shortPwrBtn", CrossPointSettings::SEARCH_BOOK) ||
        offers("longPwrBtn", CrossPointSettings::SEARCH_BOOK) ||
        offers("powerChordAction", CrossPointSettings::CHORD_SEARCH_BOOK))
      fail("The Power button choices changed");
    verifyLibraryChoice("longPressMenuAction", ShortcutOptionCatalog::LongPress);
    verifyLibraryChoice("longPressBackAction", ShortcutOptionCatalog::LongPress);
    const auto verifySleepChoice = [&](const char* key, const ShortcutOptionCatalog catalog) {
      const auto setting = std::find_if(allSettings.begin(), allSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      const auto raw = shortcutRawValue(catalog, CrossPointSettings::SLEEP);
      if (setting == allSettings.end() || raw == SHORTCUT_OPTION_UNAVAILABLE) {
        fail("Sleep shortcut is missing from %s", key);
      }
      const auto choice = std::find(setting->enumRawValues.begin(), setting->enumRawValues.end(), raw);
      const std::string expected = catalog == ShortcutOptionCatalog::PowerButton
                                       ? std::string(tr(STR_SLEEP)) + "/" + tr(STR_WAKE)
                                       : tr(STR_SLEEP);
      if (choice == setting->enumRawValues.end() ||
          sideButtonOptionLabel(*setting, static_cast<uint8_t>(choice - setting->enumRawValues.begin())) != expected) {
        fail("Sleep shortcut has the wrong label in %s", key);
      }
    };
    verifySleepChoice("shortPwrBtn", ShortcutOptionCatalog::PowerButton);
    verifySleepChoice("longPwrBtn", ShortcutOptionCatalog::PowerButton);
    for (const char* key : {"shortPwrBtn", "longPwrBtn"}) {
      const auto setting = std::find_if(allSettings.begin(), allSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      if (setting == allSettings.end()) fail("Power shortcut setting is missing: %s", key);
      for (const auto [action, label] : {std::pair{CrossPointSettings::SLEEP_ONLY, StrId::STR_SLEEP},
                                         std::pair{CrossPointSettings::WAKE_ONLY, StrId::STR_WAKE}}) {
        const auto choice = std::find(setting->enumRawValues.begin(), setting->enumRawValues.end(), action);
        if (choice == setting->enumRawValues.end() ||
            sideButtonOptionLabel(*setting, static_cast<uint8_t>(choice - setting->enumRawValues.begin())) !=
                I18N.get(label)) {
          fail("Power-only shortcut is missing or mislabeled in %s", key);
        }
      }
    }
    const uint8_t savedShortPowerAction = SETTINGS.shortPwrBtn;
    for (const auto [action, wakes] :
         {std::pair{CrossPointSettings::IGNORE, false}, std::pair{CrossPointSettings::SLEEP_ONLY, false},
          std::pair{CrossPointSettings::WAKE_ONLY, true}, std::pair{CrossPointSettings::SLEEP, true}}) {
      SETTINGS.shortPwrBtn = action;
      if (SETTINGS.shortPowerPressWakes() != wakes) fail("Short Power wake policy does not match its shortcut");
    }
    SETTINGS.shortPwrBtn = savedShortPowerAction;
    verifySleepChoice("powerChordAction", ShortcutOptionCatalog::ButtonChord);
    verifySleepChoice("longPressMenuAction", ShortcutOptionCatalog::LongPress);
    verifySleepChoice("longPressBackAction", ShortcutOptionCatalog::LongPress);
    for (const char* key : {"sideButtonUpShort", "sideButtonUpLong", "sideButtonUpDouble", "sideButtonDownShort",
                            "sideButtonDownLong", "sideButtonDownDouble"}) {
      const auto side = std::find_if(sideButtonSettings.begin(), sideButtonSettings.end(),
                                     [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      if (side != sideButtonSettings.end()) {
        const auto sleep = std::find(side->enumRawValues.begin(), side->enumRawValues.end(), CrossPointSettings::SLEEP);
        if (sleep == side->enumRawValues.end() ||
            sideButtonOptionLabel(*side, static_cast<uint8_t>(sleep - side->enumRawValues.begin())) != tr(STR_SLEEP)) {
          fail("Sleep shortcut has the wrong label in %s", key);
        }
      }
    }
    if (gpio.hasHomeKey()) {
      verifyLibraryChoice("homeButtonTapAction", ShortcutOptionCatalog::HomeButton);
      verifyLibraryChoice("homeButtonDoubleTapAction", ShortcutOptionCatalog::HomeButton);
      verifyLibraryChoice("homeButtonLongPressAction", ShortcutOptionCatalog::HomeButton);
      verifySleepChoice("homeButtonTapAction", ShortcutOptionCatalog::HomeButton);
      verifySleepChoice("homeButtonDoubleTapAction", ShortcutOptionCatalog::HomeButton);
      verifySleepChoice("homeButtonLongPressAction", ShortcutOptionCatalog::HomeButton);
    }
    if (hasSideButtonChord) {
      const auto side =
          std::find_if(sideButtonSettings.begin(), sideButtonSettings.end(),
                       [](const SettingInfo& setting) { return settingKeyIs(setting, "sideButtonChordAction"); });
      if (side == sideButtonSettings.end() || !hasLibrary(*side, ShortcutOptionCatalog::ButtonChord)) {
        fail("Library shortcut is missing from the filtered Up + Down choices");
      }
      const auto sleep =
          std::find(side->enumRawValues.begin(), side->enumRawValues.end(), CrossPointSettings::CHORD_SLEEP);
      if (sleep == side->enumRawValues.end() ||
          sideButtonOptionLabel(*side, static_cast<uint8_t>(sleep - side->enumRawValues.begin())) != tr(STR_SLEEP)) {
        fail("Sleep shortcut is missing or mislabeled in the filtered Up + Down choices");
      }
    }
    if (!QuickActions::isQuickActionSlotActionAvailable(CrossPointSettings::LIBRARY) ||
        QuickActions::actionLabel(CrossPointSettings::LIBRARY) != StrId::STR_LIBRARY) {
      fail("Library is missing from Quick Actions choices");
    }

    const uint8_t savedTrackReadingStats = SETTINGS.trackReadingStats;
    SETTINGS.trackReadingStats = 0;
    const auto statsDisabledSettings = getSettingsList();
    SETTINGS.trackReadingStats = savedTrackReadingStats;
    for (const char* key : {"sideButtonUpShort", "sideButtonUpLong", "sideButtonUpDouble", "sideButtonDownShort",
                            "sideButtonDownLong", "sideButtonDownDouble"}) {
      const auto setting = std::find_if(statsDisabledSettings.begin(), statsDisabledSettings.end(),
                                        [key](const SettingInfo& candidate) { return settingKeyIs(candidate, key); });
      if (setting == statsDisabledSettings.end() ||
          std::find(setting->enumRawValues.begin(), setting->enumRawValues.end(), CrossPointSettings::READING_STATS) !=
              setting->enumRawValues.end()) {
        fail("Reading Stats remains available in %s while tracking is disabled", key);
      }
    }
  }

  static void verifySideButtonMigrationAndInput() {
    JsonDocument original;
    SETTINGS.toJson(original);
    JsonDocument legacy;
    SETTINGS.toJson(legacy);
    for (const char* key : {"sideButtonUpShort", "sideButtonUpLong", "sideButtonDownShort", "sideButtonDownLong"}) {
      legacy[key] = nullptr;
    }
    legacy["sideButtonLayout"] = CrossPointSettings::NEXT_PREV;
    legacy["sideButtonLongPress"] = CrossPointSettings::SIDE_LONG_CHAPTER_SKIP;
    SETTINGS.fromJson(legacy.as<JsonVariantConst>());
    if (SETTINGS.sideButtonUpShort != CrossPointSettings::PAGE_TURN ||
        SETTINGS.sideButtonDownShort != CrossPointSettings::PREVIOUS_PAGE ||
        SETTINGS.sideButtonUpLong != CrossPointSettings::SIDE_NEXT_CHAPTER ||
        SETTINGS.sideButtonDownLong != CrossPointSettings::SIDE_PREVIOUS_CHAPTER)
      fail("Swapped side-button layout migration failed");

    legacy["sideButtonLayout"] = CrossPointSettings::SIDE_BUTTONS_DISABLED;
    legacy["sideButtonLongPress"] = CrossPointSettings::SIDE_LONG_FONT_SIZE;
    SETTINGS.fromJson(legacy.as<JsonVariantConst>());
    if (SETTINGS.sideButtonUpShort != CrossPointSettings::IGNORE ||
        SETTINGS.sideButtonDownShort != CrossPointSettings::IGNORE ||
        SETTINGS.sideButtonUpLong != CrossPointSettings::SIDE_INCREASE_FONT ||
        SETTINGS.sideButtonDownLong != CrossPointSettings::SIDE_DECREASE_FONT)
      fail("Disabled layout with font hold migration failed");

    legacy["sideButtonUpShort"] = CrossPointSettings::LIBRARY;
    SETTINGS.fromJson(legacy.as<JsonVariantConst>());
    if (SETTINGS.sideButtonUpShort != CrossPointSettings::LIBRARY ||
        SETTINGS.sideButtonDownShort != CrossPointSettings::IGNORE)
      fail("Partially migrated side-button choices were overwritten");

    SETTINGS.fromJson(original.as<JsonVariantConst>());
    const auto sideSettings = buildControlsSideButtonSettingsList(getSettingsList());
    const size_t expected = 11 + (deviceSupportsSideButtonChord(gpio) ? 1u : 0u);
    if (sideSettings.size() != expected) fail("Side-button menu row count mismatch");
    for (const char* key : {"sideButtonUpShort", "sideButtonUpLong", "sideButtonUpDouble", "sideButtonDownShort",
                            "sideButtonDownLong", "sideButtonDownDouble"}) {
      if (std::find_if(sideSettings.begin(), sideSettings.end(),
                       [key](const SettingInfo& setting) { return settingKeyIs(setting, key); }) == sideSettings.end())
        fail("Side-button menu is missing an individual shortcut");
    }

    ReaderButtonShortcuts shortcuts;
    mappedInputManager.simulatorInjectPress(MappedInputManager::Button::Up);
    const auto heldUp = shortcuts.update(mappedInputManager, 1000);
    if (!heldUp.consumed) fail("Side-button press was not captured");
    mappedInputManager.injectRelease(MappedInputManager::Button::Right);
    if (ReaderButtonShortcuts::shouldConsume(heldUp, mappedInputManager))
      fail("Side-button hold swallowed a chord page turn");
    mappedInputManager.clearInjectedReleases();
    mappedInputManager.simulatorClearInputFrame();
    mappedInputManager.simulatorInjectRelease(MappedInputManager::Button::Up);
    const auto shortResult = shortcuts.update(mappedInputManager, 1200);
    if (!shortResult.triggered || shortResult.longPress || shortResult.action != SETTINGS.sideButtonUpShort)
      fail("Side-button short action did not dispatch once");
    mappedInputManager.simulatorClearInputFrame();
    if (shortcuts.update(mappedInputManager, 1300).triggered) fail("Side-button release dispatched twice");

    mappedInputManager.simulatorInjectPress(MappedInputManager::Button::Down);
    shortcuts.update(mappedInputManager, 2000);
    mappedInputManager.simulatorClearInputFrame();
    const auto longResult = shortcuts.update(mappedInputManager, 2800);
    if (!longResult.triggered || !longResult.longPress || longResult.action != SETTINGS.sideButtonDownLong)
      fail("Side-button long action did not dispatch");
    mappedInputManager.suppressNextSideRelease(MappedInputManager::Button::Down);
    mappedInputManager.simulatorInjectRelease(MappedInputManager::Button::Down);
    if (mappedInputManager.wasReleased(MappedInputManager::Button::Down) ||
        shortcuts.update(mappedInputManager, 2900).triggered)
      fail("Side-button long release leaked into the next activity");
    mappedInputManager.simulatorClearInputFrame();
    if (shortcuts.update(mappedInputManager, 3000).triggered) fail("Side-button long action dispatched twice");
    verifySideButtonDoublePress();
    SETTINGS.fromJson(original.as<JsonVariantConst>());

    ButtonShortcutController lock;
    lock.toggleQuickLock(4000, QuickLockTrigger::SideUpShort);
    if (lock.tryUnlockSide(4100, true, true, false, true, false, false, false, true, ReaderUtils::SKIP_HOLD_MS) ||
        !lock.isQuickLocked())
      fail("Side-button Quick Lock unlocked on press instead of release");
    if (!lock.tryUnlockSide(4200, false, false, true, true, false, false, false, true, ReaderUtils::SKIP_HOLD_MS) ||
        lock.isQuickLocked())
      fail("Side-button short Quick Lock did not unlock on a fresh release");
    lock.toggleQuickLock(5000, QuickLockTrigger::SideDownLong);
    if (lock.tryUnlockSide(5100, false, false, false, true, true, false, false, true, ReaderUtils::SKIP_HOLD_MS))
      fail("An inherited side-button hold unlocked Quick Lock");
    lock.tryUnlockSide(5200, false, false, false, true, false, false, true, true, ReaderUtils::SKIP_HOLD_MS);
    lock.tryUnlockSide(5300, false, false, false, true, true, true, false, true, ReaderUtils::SKIP_HOLD_MS);
    if (!lock.tryUnlockSide(6000, false, false, false, true, true, false, false, true, ReaderUtils::SKIP_HOLD_MS) ||
        lock.isQuickLocked())
      fail("Side-button long Quick Lock did not unlock on a fresh hold");
    LOG_INF("SMOKE", "Side-button migration and press/release checks passed");
  }

  // No double-press action: the press fires at once. With one: a single press
  // waits for the window, a second press inside it fires the double action.
  static void verifySideButtonDoublePress() {
    using B = MappedInputManager::Button;
    using C = CrossPointSettings;
    SETTINGS.sideButtonUpShort = C::PREVIOUS_PAGE;
    SETTINGS.sideButtonUpLong = C::IGNORE;
    SETTINGS.sideButtonUpDouble = C::IGNORE;
    SETTINGS.sideButtonChordAction = C::CHORD_DISABLED;
    SETTINGS.sideButtonDoublePressMs = 220;
    ReaderButtonShortcuts shortcuts;
    const auto pass = [&](const unsigned long now) {
      const auto result = shortcuts.update(mappedInputManager, now);
      mappedInputManager.simulatorClearInputFrame();
      return result;
    };
    const auto pressUp = [&](const unsigned long now) {
      mappedInputManager.simulatorInjectPress(B::Up);
      return pass(now);
    };
    const auto releaseUp = [&](const unsigned long now) {
      mappedInputManager.simulatorInjectRelease(B::Up);
      return pass(now);
    };

    const auto instant = pressUp(10000);
    if (!instant.triggered || instant.action != C::PREVIOUS_PAGE) fail("Side button waited without a double action");
    if (releaseUp(10050).triggered || shortcuts.pending()) fail("Side button fired twice without a double action");

    SETTINGS.sideButtonUpDouble = C::LIBRARY;
    if (pressUp(11000).triggered || releaseUp(11050).triggered || !shortcuts.pending())
      fail("Single press did not wait for its double-press window");
    if (pass(11200).triggered) fail("Single press fired inside its double-press window");
    const auto single = pass(11280);
    if (!single.triggered || single.doublePress || single.action != C::PREVIOUS_PAGE || shortcuts.pending())
      fail("Single press did not fire after its double-press window");

    pressUp(12000);
    releaseUp(12050);
    const auto twice = pressUp(12200);
    if (!twice.triggered || !twice.doublePress || twice.action != C::LIBRARY ||
        ReaderButtonShortcuts::quickLockTrigger(twice) != QuickLockTrigger::SideUpDouble)
      fail("Double press did not fire on the second press");
    if (releaseUp(12250).triggered || pass(12600).triggered) fail("Double press also fired a single press");

    // A second press that comes too late is a new single press; neither is lost.
    pressUp(13000);
    releaseUp(13050);
    const auto late = pressUp(13400);
    if (!late.triggered || late.doublePress || late.action != C::PREVIOUS_PAGE)
      fail("Late second press lost the first");
    releaseUp(13450);
    if (!pass(13700).triggered) fail("Late second press was lost");

    pressUp(14000);
    releaseUp(14050);
    if (pass(17000).triggered) fail("A press from before another screen fired on return");
    LOG_INF("SMOKE", "Side-button double press checks passed");
  }

  // Orientation Aware side and front pairs: the short press follows the
  // direction the key points at on screen, the long press stays on its key.
  static void verifyPageTurnDirections() {
    using B = MappedInputManager::Button;
    using C = CrossPointSettings;
    JsonDocument original;
    SETTINGS.toJson(original);
    MappedInputManager input(gpio, renderer);
    input.setReaderMode(true);
    input.setMenuMode(false);
    SETTINGS.readerFrontButtonsEnabled = 0;
    SETTINGS.frontButtonLeft = HalGPIO::BTN_LEFT;
    SETTINGS.frontButtonRight = HalGPIO::BTN_RIGHT;
    SETTINGS.sideButtonUpShort = C::PREVIOUS_PAGE;
    SETTINGS.sideButtonDownShort = C::PAGE_TURN;
    SETTINGS.sideButtonUpLong = SETTINGS.frontButtonLeftLong = C::LIBRARY;
    SETTINGS.sideButtonDownLong = SETTINGS.frontButtonRightLong = C::FORCE_REFRESH;
    SETTINGS.sideButtonOrientationAware = 1;
    SETTINGS.frontButtonOrientationAware = C::FRONT_ORIENTATION_AWARE_NAV_BUTTONS;
    if (buildPageTurnDirectionsSettingsList(getSettingsList()).size() != 4) fail("Page Turn Directions rows missing");
    for (const bool reversed : {false, true}) {
      SETTINGS.pageTurnLeft = reversed ? C::PAGE_DIRECTION_NEXT : C::PAGE_DIRECTION_PREVIOUS;
      SETTINGS.pageTurnRight = reversed ? C::PAGE_DIRECTION_PREVIOUS : C::PAGE_DIRECTION_NEXT;
      SETTINGS.pageTurnUp = C::PAGE_DIRECTION_PREVIOUS;
      SETTINGS.pageTurnDown = C::PAGE_DIRECTION_NEXT;
      for (const uint8_t orientation : {C::PORTRAIT, C::LANDSCAPE_CW, C::INVERTED, C::LANDSCAPE_CCW}) {
        SETTINGS.orientation = orientation;
        for (const bool front : {false, true}) {
          if (front && !input.hasLeftRightButtons()) continue;
          // Side keys on one edge (Sticky) point up and down in portrait, so
          // they point left and right in landscape; the others in portrait.
          // Portrait itself keeps its assignments.
          const bool oneEdge = !front && !deviceUsesHorizontalSideButtonsForMenus(gpio);
          const bool swapped =
              orientation == C::INVERTED || orientation == (oneEdge ? C::LANDSCAPE_CW : C::LANDSCAPE_CCW);
          const bool pointsSideways =
              oneEdge ? orientation == C::LANDSCAPE_CW || orientation == C::LANDSCAPE_CCW : orientation == C::INVERTED;
          const auto first = reversed && pointsSideways ? C::PAGE_TURN : C::PREVIOUS_PAGE;
          const auto second = first == C::PAGE_TURN ? C::PREVIOUS_PAGE : C::PAGE_TURN;
          const auto back = front ? B::Left : B::Up;
          const auto forward = front ? B::Right : B::Down;
          if (input.readerPageTurnAction(back, C::PREVIOUS_PAGE) != first ||
              input.readerPageTurnAction(forward, C::PAGE_TURN) != second)
            fail("Page turn direction preference is wrong after rotation");
          if (input.readerNavigationLongAction(back) != (swapped ? C::FORCE_REFRESH : C::LIBRARY) ||
              input.readerNavigationLongAction(forward) != (swapped ? C::LIBRARY : C::FORCE_REFRESH))
            fail("Rotation moved a long press to another key");
        }
      }
    }
    SETTINGS.orientation = C::INVERTED;
    if (input.readerPageTurnAction(B::Up, C::LIBRARY) != C::LIBRARY) fail("Preferences replaced a custom action");
    SETTINGS.sideButtonUpShort = C::PAGE_TURN;
    if (input.readerPageTurnAction(B::Up, C::PAGE_TURN) != C::PAGE_TURN) fail("Next/Next pair changed");
    SETTINGS.fromJson(original.as<JsonVariantConst>());
    LOG_INF("SMOKE", "Page turn directions passed");
  }

  // The light drawer's chapter title: one line if it fits, two if not, also
  // without spaces, and an ellipsis only at the very end.
  static void verifyFrontlightChapterLines() {
    RenderLock lock;
    const auto linesFor = [](const std::string& chapter, const std::string& parent, const int maxLines) {
      FrontlightPanelContext context;
      context.activeReaderBook = true;
      context.bookDetails.title = "Book";
      context.bookDetails.chapter = chapter;
      context.bookDetails.chapterParent = parent;
      FrontlightPanelActivity panel(renderer, mappedInputManager, std::move(context));
      return panel.simulatorChapterLines(maxLines);
    };
    const std::string words =
        "A chapter title with many more words than one line of the drawer can hold at once, so it wraps";
    const std::string unbroken(90, 'M');
    const auto cut = [](const std::string& line) { return line.ends_with("\xE2\x80\xA6"); };
    if (linesFor("Short", "", 2) != std::vector<std::string>{"Short"}) fail("Short drawer chapter title changed");
    if (!linesFor("", "Part", 2).empty()) fail("Drawer shows a chapter line without a chapter");
    if (!linesFor(words, "", 0).empty()) fail("Drawer chapter title ignores its line limit");
    for (const auto& title : {words, unbroken}) {
      const auto two = linesFor(title, "", 2);
      if (two.size() != 2 || cut(two[0])) fail("Long drawer chapter title does not use two lines");
      const auto one = linesFor(title, "", 1);
      if (one.size() != 1 || !cut(one[0])) fail("One-line drawer chapter title is not cut");
    }
    LOG_INF("SMOKE", "Frontlight chapter lines passed");
  }

  [[noreturn]] static void fail(const char* message) {
    LOG_ERR("SMOKE", "%s", message);
    std::_Exit(2);
  }

  template <typename... Args>
  [[noreturn]] static void fail(const char* format, Args... args) {
    logPrintf("ERR", "SMOKE", format, args...);
    logPrintf("ERR", "SMOKE", "\n");
    std::_Exit(2);
  }

  static void renderCurrentStep(const char* name) {
    LOG_INF("SMOKE", "Rendering %s", name);
    if (activityManager.requestUpdateAndWait() != RequestUpdateResult::Rendered) {
      fail("Render was rejected for %s", name);
    }
  }

  void queueStep(const char* name, SmokeStep nextStep, int framesToSettle = 3) {
    activeStepName = name;
    settleFrames = framesToSettle;
    step = nextStep;
  }

  void verifyLoadingPopupBackdrop() {
    RenderLock lock;
    const auto originalOrientation = renderer.getOrientation();
    for (const auto orientation : {GfxRenderer::Portrait, GfxRenderer::LandscapeClockwise,
                                   GfxRenderer::PortraitInverted, GfxRenderer::LandscapeCounterClockwise}) {
      renderer.setOrientation(orientation);
      const int width = renderer.getScreenWidth();
      const int height = renderer.getScreenHeight();
      renderer.clearScreen();
      for (int y = 0; y < height; y += 7) renderer.drawLine(0, y, width - 1, y);
      const size_t bytes = renderer.getRegionByteSize(0, 0, width, height);
      std::vector<uint8_t> before(bytes), after(bytes);
      if (!renderer.copyRegionToBuffer(0, 0, width, height, before.data(), bytes))
        fail("Could not snapshot loading popup backdrop");
      GUI.drawPopup(renderer, tr(STR_LOADING_POPUP), true);
      if (!renderer.copyRegionToBuffer(0, 0, width, height, after.data(), bytes) || before != after)
        fail("Loading popup changed the underlying framebuffer");
    }
    renderer.setOrientation(originalOrientation);
    renderer.clearScreen();
    LOG_INF("SMOKE", "Loading popup preserves backdrop in all orientations");
  }

  // The picture viewer's decode: a 16x16 image, left half black and right half white, enlarged to 45x45 levels.
  static void verifyImageZoomDecode() {
    static constexpr uint8_t PNG[] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49,
                                      0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10, 0x08, 0x00,
                                      0x00, 0x00, 0x00, 0x3A, 0x98, 0xA0, 0xBD, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44,
                                      0x41, 0x54, 0x78, 0xDA, 0x63, 0x64, 0x80, 0x82, 0xFF, 0x50, 0x9A, 0x89, 0x01,
                                      0x0D, 0x8C, 0x2C, 0x01, 0x00, 0x18, 0x18, 0x01, 0x1F, 0x89, 0xA7, 0x0E, 0x55,
                                      0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    // Padded: JPEGDEC refuses a file under 256 bytes.
    static constexpr uint8_t JPG[256] = {
        0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00,
        0x01, 0x00, 0x00, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03,
        0x03, 0x04, 0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0A, 0x07, 0x07, 0x06, 0x08,
        0x0C, 0x0A, 0x0C, 0x0C, 0x0B, 0x0A, 0x0B, 0x0B, 0x0D, 0x0E, 0x12, 0x10, 0x0D, 0x0E, 0x11, 0x0E, 0x0B,
        0x0B, 0x10, 0x16, 0x10, 0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0C, 0x0F, 0x17, 0x18, 0x16, 0x14, 0x18,
        0x12, 0x14, 0x15, 0x14, 0xFF, 0xC0, 0x00, 0x0B, 0x08, 0x00, 0x10, 0x00, 0x10, 0x01, 0x01, 0x11, 0x00,
        0xFF, 0xC4, 0x00, 0x15, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x0A, 0x09, 0xFF, 0xC4, 0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xDA, 0x00, 0x08, 0x01, 0x01,
        0x00, 0x00, 0x3F, 0x00, 0x95, 0x45, 0x50, 0x2A, 0xE5, 0x50, 0xFF, 0xD9};
    const std::pair<const char*, std::span<const uint8_t>> files[] = {{"/smoke-zoom.png", PNG},
                                                                      {"/smoke-zoom.jpg", JPG}};
    for (const auto& [path, bytes] : files) {
      FsFile file;
      if (!Storage.openFileForWrite("SMOKE", path, file) || file.write(bytes.data(), bytes.size()) != bytes.size())
        fail("Could not write the zoom picture");
      file.close();
      constexpr int SIDE = 45;
      std::vector<uint8_t> pixels(ImageBlock::packedBytes(SIDE, SIDE));
      const std::atomic<bool> cancel{false};
      const ImageBlock image(path, "", 16, 16);
      if (!image.decodePixels(renderer, SIDE, SIDE, pixels.data(), cancel)) fail("Zoom decode failed for %s", path);
      const auto level = [&pixels](const int x, const int y) {
        return (pixels[y * ((SIDE + 3) / 4) + x / 4] >> (6 - x % 4 * 2)) & 3;
      };
      for (const int y : {0, SIDE / 2, SIDE - 1}) {
        if (level(2, y) != 0 || level(SIDE - 3, y) != 3) fail("Zoom decode of %s is wrong at row %d", path, y);
      }
      Storage.remove(path);
    }
    LOG_INF("SMOKE", "Picture viewer decodes PNG and JPEG at a larger size");
  }

  static void verifyWakePowerReaderShortcut() {
    if (!activityManager.isCurrentActivityNamed("EpubReader")) return;
    auto* reader = activityManager.simulatorCurrentActivity();
    const uint8_t savedShort = SETTINGS.shortPwrBtn;
    const uint8_t savedLong = SETTINGS.longPwrBtn;
    const uint8_t savedSlot = SETTINGS.quickActionSlots[0];
    SETTINGS.shortPwrBtn = CrossPointSettings::SHORT_PWRBTN::QUICK_LOCK;
    SETTINGS.longPwrBtn = CrossPointSettings::SHORT_PWRBTN::QUICK_ACTIONS;
    SETTINGS.quickActionSlots[0] = CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH;

    // Apply the same mapped-input guards as a Power-button wake, then exercise
    // the reader's independent long-press route across the hold and release.
    mappedInputManager.suppressNextPowerRelease();
    mappedInputManager.suppressNextPowerConfirmRelease();
    mappedInputManager.simulatorInjectPress(MappedInputManager::Button::Power);
    mappedInputManager.update();
    delay(SETTINGS.getPowerButtonLongPressDuration() + 10);
    if (!mappedInputManager.isPhysicalPressed(MappedInputManager::Button::Power)) fail("Wake test lost Power hold");
    reader->loop();
    if (reader->blocksGlobalInput()) fail("Wake Power hold opened Quick Actions");

    mappedInputManager.simulatorInjectRelease(MappedInputManager::Button::Power);
    mappedInputManager.update();
    reader->loop();
    if (reader->blocksGlobalInput()) fail("Wake Power release opened Quick Actions");
    mappedInputManager.simulatorClearInputFrame();
    mappedInputManager.update();

    mappedInputManager.simulatorInjectPress(MappedInputManager::Button::Power);
    mappedInputManager.update();
    delay(SETTINGS.getPowerButtonLongPressDuration() + 10);
    reader->loop();
    if (!reader->blocksGlobalInput()) fail("Fresh long Power press did not open Quick Actions");
    mappedInputManager.simulatorInjectRelease(MappedInputManager::Button::Power);
    mappedInputManager.update();
    reader->loop();
    mappedInputManager.simulatorClearInputFrame();
    mappedInputManager.update();
    mappedInputManager.simulatorInjectRelease(MappedInputManager::Button::Back);
    reader->loop();
    mappedInputManager.simulatorClearInputFrame();
    if (reader->blocksGlobalInput()) fail("Wake test could not close Quick Actions");
    SETTINGS.shortPwrBtn = savedShort;
    SETTINGS.longPwrBtn = savedLong;
    SETTINGS.quickActionSlots[0] = savedSlot;
    LOG_INF("SMOKE", "Wake Power hold/release ignored; fresh long press opens Quick Actions");
  }

  // The SDK measures a twist in the panel's touch frame and the reader turns by
  // its sign. Every board maps its digitizer into that frame (the swap/flip
  // that makes taps land), so the sign is right on all of them as long as each
  // reading orientation keeps a clockwise turn clockwise; a mirroring step in
  // tapToLogical would make a twist turn the page the wrong way.
  void verifyTwoFingerRotationHandedness() {
#if CROSSDINK_APP_CAP_TOUCH
    RenderLock lock;
    const auto originalOrientation = renderer.getOrientation();
    // Normalized panel coordinates, Y down: the second line is the first one
    // turned 30 degrees clockwise about the panel center.
    const float lines[2][4] = {{0.40f, 0.50f, 0.60f, 0.50f}, {0.4134f, 0.45f, 0.5866f, 0.55f}};
    for (const auto orientation : {GfxRenderer::Portrait, GfxRenderer::LandscapeClockwise,
                                   GfxRenderer::PortraitInverted, GfxRenderer::LandscapeCounterClockwise}) {
      renderer.setOrientation(orientation);
      int logical[2][4] = {};
      for (int line = 0; line < 2; ++line) {
        renderer.tapToLogical(lines[line][0], lines[line][1], logical[line][0], logical[line][1]);
        renderer.tapToLogical(lines[line][2], lines[line][3], logical[line][2], logical[line][3]);
      }
      const int64_t fromDx = logical[0][2] - logical[0][0];
      const int64_t fromDy = logical[0][3] - logical[0][1];
      const int64_t toDx = logical[1][2] - logical[1][0];
      const int64_t toDy = logical[1][3] - logical[1][1];
      if (fromDx * toDy - fromDy * toDx <= 0) {
        fail("Clockwise panel twist reads counterclockwise in orientation %d", static_cast<int>(orientation));
      }
    }
    renderer.setOrientation(originalOrientation);
    for (uint8_t orientation = 0; orientation < CrossPointSettings::ORIENTATION_COUNT; ++orientation) {
      if (ReaderUtils::rotatedOrientation(ReaderUtils::rotatedOrientation(orientation, true), false) != orientation) {
        fail("Opposite two-finger rotations do not return to orientation %u", orientation);
      }
    }
    LOG_INF("SMOKE", "Two-finger rotation keeps its direction in all orientations");
#endif
  }

#if CROSSDINK_SCALABLE_FONTS
  void verifyBlockFontSizes(const int readerFontId) {
    RenderLock lock;
    const int baseFont = renderer.getFontIdForSize(readerFontId, 12);
    if (renderer.getFontPointSize(baseFont) != 12) fail("Missing scalable body size");
    for (const uint8_t points : {8, 12, 24, 32, 44}) {
      if (renderer.getFontPointSize(renderer.getFontIdForSize(baseFont, points)) != points)
        fail("Missing scalable content size %u", unsigned(points));
    }
    const std::string path = "/block-font-smoke.xhtml";
    if (!Storage.writeFile(path.c_str(),
                           "<html><body><h1>Heading Heading Heading Heading Heading</h1>"
                           "<p style=\"font-size:150%\">Large Large Large</p><p>Body Body Body</p></body></html>"))
      fail("Cannot write block font fixture");
    Epub book("/block-font-smoke.epub", "/.crossdink");
    CssParser css("/.crossdink/block-font-smoke");
    unsigned checked = 0;
    ChapterHtmlSlimParser parser(
        book, path, renderer, baseFont, 1.0f, false, false, 1, 320, 600, false, false, false, 0,
        [&](std::unique_ptr<Page> page, uint16_t, uint16_t, uint32_t, uint32_t) {
          FsFile file;
          if (!Storage.openFileForWrite("SMOKE", "/block-font-page", file) || !page->serialize(file))
            fail("Cannot save sized page");
          file.close();
          if (!Storage.openFileForRead("SMOKE", "/block-font-page", file)) fail("Cannot reload sized page");
          auto restored = Page::deserialize(file);
          file.close();
          if (!restored) fail("Sized page cache did not round trip");
          int bottom = 0;
          for (const auto& element : restored->elements) {
            if (element->getTag() != TAG_PageLine) continue;
            const auto& line = static_cast<const PageLine&>(*element);
            const auto& block = *line.getBlock();
            if (!block.wordCount()) continue;
            const char* word = block.wordText(0);
            const int expected = std::strcmp(word, "Heading") == 0 ? 24 : std::strcmp(word, "Large") == 0 ? 18 : 12;
            const int actualFont = block.resolvedFontId(renderer, baseFont);
            if (block.getBlockStyle().fontSize != expected || renderer.getFontPointSize(actualFont) != expected ||
                block.getBlockStyle().lineHeight != renderer.getLineHeight(actualFont))
              fail("Sized page metrics mismatch: %s", word);
            if (line.yPos < bottom || line.yPos + block.getBlockStyle().lineHeight > 600)
              fail("Sized page lines overlap or overflow");
            bottom = line.yPos + block.getBlockStyle().lineHeight;
            ++checked;
          }
          restored->renderText(renderer, baseFont, 0, 0);
        },
        true, "", "", 0, {}, nullptr, &css);
    if (!parser.parseAndBuildPages() || checked < 3) fail("Block font parser smoke failed");
    WordSelectNavigator navigator;
    WordSelectNavigator::WordInfo word;
    word.textLen = word.lookupLen = 7;
    word.screenX = 20;
    word.screenY = 20;
    word.width = 100;
    word.setLineHeight(60);
    word.fontId = renderer.getFontIdForSize(baseFont, 24);
    navigator.load({word}, {{20, 0, 1}}, "Heading", false);
    bool hit = false;
    navigator.selectWordAtPoint(50, 75, 20, &hit);
    if (!hit) fail("Heading word selection used body height");
    Storage.remove(path.c_str());
    Storage.remove("/block-font-page");
    LOG_INF("SMOKE", "Block font sizes: layout, cache, rendering and selection passed");
  }
#endif

  static void verifyCachedHomeProgressMigration() {
    const RecentBook book{"/books/legacy-home-smoke.epub", "Legacy Home smoke", {}, {}};
    const std::string legacy = "/.crosspoint/epub_" + std::to_string(std::hash<std::string>{}(book.path));
    const std::string current = Epub::cachePathForFilePath(book.path, "/.crossdink");
    if (legacy == current || Storage.exists(book.path.c_str())) fail("Invalid legacy Home fixture");
    if (!Storage.mkdir(legacy.c_str())) fail("Cannot create legacy Home cache");
    RecentBookProgress::saveCachedEpubPercent(legacy, 42.5f);
    // There is deliberately no EPUB or book.bin. This must copy and read the
    // tiny saved percentage without attempting to open, parse or index a book,
    // and leave the /.crosspoint original for older firmware.
    if (RecentBookProgress::loadCachedEpubPercent(book) != 42.5f || !Storage.exists(legacy.c_str()) ||
        !Storage.exists(current.c_str()) || BookMetadataCache::exists(current))
      fail("Home did not recover legacy cached progress without opening the EPUB");
    if (!Storage.mkdir(legacy.c_str())) fail("Cannot recreate stale legacy Home cache");
    RecentBookProgress::saveCachedEpubPercent(legacy, 90.0f);
    if (RecentBookProgress::loadCachedEpubPercent(book) != 42.5f || !Storage.exists(legacy.c_str()))
      fail("Stale legacy progress replaced the current Home cache");
    if (!Storage.removeDir(legacy.c_str()) || !Storage.removeDir(current.c_str())) fail("Cannot remove Home fixtures");
    LOG_INF("SMOKE", "Legacy Home progress migration without EPUB loading passed");
  }

  static uint64_t hashBytes(const uint8_t* bytes, size_t size, uint64_t hash = 14695981039346656037ull) {
    for (size_t i = 0; i < size; ++i) {
      hash ^= bytes[i];
      hash *= 1099511628211ull;
    }
    return hash;
  }

  static uint64_t hashCarouselCache() {
    FsFile file;
    if (!Storage.openFileForRead("SMOKE", "/.crossdink/home_carousel_cache_0.bin", file)) {
      fail("Carousel did not publish an artwork cache");
    }
    if (file.size() < renderer.getBufferSize() || file.size() >= 2 * renderer.getBufferSize()) {
      file.close();
      fail("Carousel snapshot must contain only one viewed artwork frame");
    }
    uint64_t hash = 14695981039346656037ull;
    uint8_t bytes[128];
    int count;
    while ((count = file.read(bytes, sizeof(bytes))) > 0) hash = hashBytes(bytes, count, hash);
    file.close();
    return hash;
  }

  void queueCarouselSwipe(bool next) {
    ++carouselCachePass;
    inputScript.clear();
    scriptIndex = 0;
    inputCompletionStep = SmokeStep::CarouselHome;
#if CROSSDINK_APP_CAP_TOUCH
    if (mappedInputManager.hasTouchHardware()) {
      const int startX = renderer.getScreenWidth() * (next ? 3 : 1) / 4;
      const int endX = renderer.getScreenWidth() * (next ? 1 : 3) / 4;
      const int y = renderer.getScreenHeight() / 2;
      inputScript.push_back(touchDown(startX, y));
      inputScript.push_back(touchMove(endX, y));
      inputScript.push_back(touchRelease(endX, y));
    } else
#endif
    {
      addTap(next ? MappedInputManager::Button::Right : MappedInputManager::Button::Left);
    }
    inputScript.push_back(render("Carousel viewed position", 8));
    step = SmokeStep::ReaderInput;
  }

  void verifyCarouselCacheReturn() {
    const auto writtenAt = std::filesystem::last_write_time("fs_/.crossdink/home_carousel_cache_0.bin");
    const uint64_t cacheHash = hashCarouselCache();
    uint64_t screenHash;
    {
      RenderLock lock;
      screenHash = hashBytes(renderer.getFrameBuffer(), renderer.getBufferSize());
    }
    if (carouselCachePass == 0) {
      if (Storage.exists("/.crossdink/home_carousel_cache_1.bin") ||
          Storage.exists("/.crossdink/home_carousel_cache_2.bin")) {
        fail("Carousel eagerly prepared unviewed positions");
      }
      carouselCacheWrittenAt = writtenAt;
      carouselCacheHash = cacheHash;
      const RecentBook& book = RECENT_BOOKS.getBooks().front();
      const std::string cachePath = Epub::resolveCachePathForFilePath(book.path, "/.crossdink");
      const float oldProgress = RecentBookProgress::loadCachedEpubPercent(book);
      RecentBookProgress::saveCachedEpubPercent(cachePath, oldProgress < 50.0f ? 75.0f : 25.0f);
      // The reader's exit copy is still held and would hide a file written behind it.
      ReaderExitSave::flush();
      BookReadingStats stats = BookReadingStats::load(cachePath);
      stats.sessionCount = 1;
      stats.totalReadingSeconds += 7200;
      if (!stats.save(cachePath)) fail("Cannot save carousel stats fixture");
    } else if (carouselCachePass <= 2) {
      if (writtenAt != carouselCacheWrittenAt || cacheHash != carouselCacheHash) {
        fail("Reading progress/stats or tracking settings rebuilt the carousel artwork");
      }
      if (screenHash == carouselScreenHash) fail("Carousel restored stale progress/stats or menu pixels");
      if (carouselCachePass == 1) {
        SETTINGS.trackReadingStats = 0;
      } else {
        SETTINGS.screenInverted = !SETTINGS.screenInverted;
      }
    } else if (carouselCachePass == 3) {
      if (cacheHash == carouselCacheHash) fail("Dark Mode did not invalidate carousel artwork");
      carouselCacheHash = cacheHash;
      const RecentBook book = RECENT_BOOKS.getBooks().front();
      if (!RECENT_BOOKS.updateBook(book.path, "Changed carousel title", book.author, book.coverBmpPath,
                                   book.coverState))
        fail("Cannot update carousel title fixture");
    } else if (carouselCachePass == 4) {
      if (cacheHash == carouselCacheHash) fail("Title changes did not invalidate carousel artwork");
      carouselCacheHash = cacheHash;
      carouselCacheWrittenAt = writtenAt;
      queueCarouselSwipe(true);
      return;
    } else {
      if (cacheHash != carouselCacheHash || writtenAt != carouselCacheWrittenAt) {
        fail("Navigating the carousel rewrote an already cached position");
      }
      const bool secondExists = Storage.exists("/.crossdink/home_carousel_cache_1.bin");
      if (!secondExists || Storage.exists("/.crossdink/home_carousel_cache_2.bin")) {
        fail("Carousel navigation did not cache only the viewed position");
      }
      const auto secondWrittenAt = std::filesystem::last_write_time("fs_/.crossdink/home_carousel_cache_1.bin");
      const int selected = carouselCachePass == 5 ? 1 : 0;
      if (activityManager.getCurrentBookPath() != RECENT_BOOKS.getBooks()[selected].path) {
        fail("Carousel swipe did not select the expected book");
      }
      if (carouselCachePass == 5) {
        carouselSecondWrittenAt = secondWrittenAt;
        queueCarouselSwipe(false);
        return;
      }
      if (secondWrittenAt != carouselSecondWrittenAt) fail("Carousel rewrote the previous position while leaving it");
      LOG_INF("SMOKE", "Carousel lazy cache, live progress/stats/menu, Dark Mode and title invalidation passed");
      step = SmokeStep::Done;
      return;
    }
    carouselScreenHash = screenHash;
    ++carouselCachePass;
    activityManager.goHome();
    queueStep("Carousel return cache", SmokeStep::CarouselHome, 8);
  }

  void tickImpl() {
    mappedInputManager.simulatorClearInputFrame();

    if (settleFrames > 0) {
      --settleFrames;
      if (settleFrames == 0 && activeStepName != nullptr) {
        renderCurrentStep(activeStepName);
        activeStepName = nullptr;
      }
      return;
    }

    switch (step) {
      case SmokeStep::Start:
        LOG_INF("SMOKE", "Starting simulator smoke test");
        verifyLoadingPopupBackdrop();
        verifyTwoFingerRotationHandedness();
        verifyCachedHomeProgressMigration();
        if (!CrossPointSettings::verifySleepTimeoutMigrationContract()) {
          fail("Sleep timeout migration contract failed");
        }
        if (!CrossPointSettings::verifySleepScreenMigrationContract()) {
          fail("Sleep screen migration contract failed");
        }
        if (!SimulatorHomeKeyInput::verifyTimingContract()) {
          fail("Simulator Home key timing contract failed");
        }
        verifyUpDownShortcutAvailability();
        verifySideButtonMigrationAndInput();
        verifyPageTurnDirections();
        verifyFrontlightChapterLines();
        verifyReaderControlsSettings();
        verifyMixedPageGestures();
#if CROSSDINK_SCALABLE_FONTS
        verifyBlockFontSizes(sdFontSystem.ensureBuiltInReaderFont(renderer));
        if (const char* family = std::getenv("CROSSDINK_SIMULATOR_SMOKE_FONT_FAMILY")) {
          // Exercise the production registry, adapter, size cache, and dictionary
          // handoff before the normal reader navigation smoke sequence.
          sdFontSystem.ensureRegistry();
          sdFontSystem.releaseRegistry();
          sdFontSystem.ensureRegistry();
          for (const auto& summary : sdFontSystem.registry().getFamilies()) {
            if (!summary.files.empty()) fail("Font names eagerly loaded detail paths");
          }
          const auto* info = sdFontSystem.registry().findFamily(family);
          if (!info || !info->isScalable()) fail("TTF family not discovered: %s", family);
          const auto picker = buildFontFamilySetting(&sdFontSystem.registry());
          const std::string expectedLabel = std::string(family) + " (8-22pt)";
          const auto item = std::find(picker.enumStringValues.begin(), picker.enumStringValues.end(), expectedLabel);
          if (item == picker.enumStringValues.end()) fail("TTF family missing from picker: %s", family);
          picker.valueSetter(static_cast<uint8_t>(item - picker.enumStringValues.begin()));
          if (std::strcmp(SETTINGS.sdFontFamilyName, family) != 0) fail("TTF picker selected the wrong family");
          SETTINGS.readerFontPointSize = 12;
          sdFontSystem.ensureLoaded(renderer);
          const int original = SETTINGS.getReaderFontId();
          verifyBlockFontSizes(original);
          const TtfRenderProfile initialProfile = TTF_RENDER_PROFILES.profileFor(family);
          TtfRenderProfile nativeProfile = initialProfile;
          nativeProfile.hinting = 1;  // TtfRenderProfile: Native
          nativeProfile.interpreter = 0;
          if (!TTF_RENDER_PROFILES.setProfile(family, nativeProfile)) fail("TTF native profile was not persisted");
          if (!sdFontSystem.reloadActiveScalableFamily(renderer, family)) fail("TTF native profile reload failed");
          const int nativeId = SETTINGS.getReaderFontId();
          if (nativeId == original || nativeId == SETTINGS.getBuiltInReaderFontId())
            fail("TTF native profile did not replace the resident font identity");
          if (!TTF_RENDER_PROFILES.setProfile(family, initialProfile)) fail("TTF initial profile was not restored");
          if (!sdFontSystem.reloadActiveScalableFamily(renderer, family)) fail("TTF initial profile reload failed");
          if (SETTINGS.getReaderFontId() != original) fail("TTF profile round trip changed font identity");
          if (ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Resident TTF family incorrectly requests loading feedback");
          }
          sdFontSystem.releaseLoadedFont(renderer);
          if (!ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Released TTF family suppressed loading feedback");
          }
          sdFontSystem.ensureLoaded(renderer);
          if (ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Reloaded TTF family incorrectly requests loading feedback");
          }
          sdFontSystem.releaseRegistry();
          if (!ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Released TTF catalog suppressed loading feedback");
          }
          sdFontSystem.ensureRegistry();
          if (ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Reloaded TTF catalog incorrectly requests loading feedback");
          }
          sdFontSystem.markRegistryDirty();
          if (!ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Dirty TTF family suppressed loading feedback");
          }
          sdFontSystem.ensureLoaded(renderer);
          if (ReaderUtils::shouldShowFontPreviewLoading(family)) {
            fail("Reloaded dirty TTF family incorrectly requests loading feedback");
          }
          SETTINGS.readerFontPointSize = 22;
          sdFontSystem.releaseRegistry();
          if (ReaderUtils::changeReaderFontSizeWithFeedback(renderer, true, FontSizeStepMode::Clamp) ||
              SETTINGS.readerFontPointSize != 22)
            fail("Cold resize at maximum size did not remain clamped");
          SETTINGS.readerFontPointSize = 12;
          sdFontSystem.releaseRegistry();
          if (!ReaderUtils::changeReaderFontSizeWithFeedback(renderer, true, FontSizeStepMode::Clamp) ||
              SETTINGS.readerFontPointSize != 13)
            fail("Resize did not lazily reload indexed SD sizes");
          sdFontSystem.ensureLoaded(renderer);
          if (!ReaderUtils::changeReaderFontSizeWithFeedback(renderer, false, FontSizeStepMode::Clamp) ||
              SETTINGS.readerFontPointSize != 12)
            fail("Reverse resize did not use indexed sizes");
          sdFontSystem.ensureLoaded(renderer);
          if (original == SETTINGS.getBuiltInReaderFontId()) fail("TTF activation fell back");
          for (uint8_t points : {uint8_t(14), uint8_t(12)}) {
            SETTINGS.readerFontPointSize = points;
            sdFontSystem.ensureLoaded(renderer);
            if (SETTINGS.getReaderFontId() == SETTINGS.getBuiltInReaderFontId()) fail("TTF size activation failed");
          }
          if (SETTINGS.getReaderFontId() != original) fail("TTF size identity changed on reuse");
          if (std::getenv("CROSSDINK_SIMULATOR_SMOKE_ISOLATED_FONTS")) {
            // A clean resize must use resident metadata, even with the cache temporarily unavailable.
            namespace fs = std::filesystem;
            fs::rename("fs_/.crossdink/font-catalog.bin", "fs_/.crossdink/font-catalog.saved");
            if (!ReaderUtils::changeReaderFontSizeWithFeedback(renderer, true, FontSizeStepMode::Clamp))
              fail("Clean resize failed");
            sdFontSystem.ensureLoaded(renderer);
            if (fs::exists("fs_/.crossdink/font-catalog.bin")) fail("Clean resize reread/rebuilt the index");
            fs::rename("fs_/.crossdink/font-catalog.saved", "fs_/.crossdink/font-catalog.bin");
            if (!ReaderUtils::changeReaderFontSizeWithFeedback(renderer, false, FontSizeStepMode::Clamp))
              fail("Clean reverse resize failed");
            sdFontSystem.ensureLoaded(renderer);
          }
          const auto dictionary = sdFontSystem.activateDictionaryFont(renderer, family, 16);
          if (!dictionary.usingDictionaryFont) fail("TTF dictionary activation failed");
          if (sdFontSystem.restoreReaderFont(renderer) != original) fail("TTF reader restoration changed identity");
          // Cold dictionary activation has no persistent book-layout identity.
          // Restoring that same family must rebuild its normal reader identity.
          sdFontSystem.releaseLoadedFont(renderer);
          const auto temporaryDictionary = sdFontSystem.activateDictionaryFont(renderer, family, 12);
          if (!temporaryDictionary.usingDictionaryFont || temporaryDictionary.fontId == original)
            fail("Cold TTF dictionary did not use a temporary identity");
          const auto reusedDictionary = sdFontSystem.activateDictionaryFont(renderer, family, 12);
          if (reusedDictionary.fontId != temporaryDictionary.fontId)
            fail("Active TTF dictionary family was not reused");
          if (sdFontSystem.restoreReaderFont(renderer) != original)
            fail("Temporary dictionary identity escaped into reader restoration");
          sdFontSystem.releaseLoadedFont(renderer);
          if (!sdFontSystem.activateDictionaryFont(renderer, family, 12).usingDictionaryFont)
            fail("Cold TTF dictionary reload failed");
          sdFontSystem.ensureLoaded(renderer);
          if (SETTINGS.getReaderFontId() != original)
            fail("Reader ensureLoaded reused a temporary dictionary identity");
          sdFontSystem.releaseLoadedFont(renderer);
          sdFontSystem.ensureLoaded(renderer);
          if (SETTINGS.getReaderFontId() != original) fail("TTF reload changed identity");
          if (std::getenv("CROSSDINK_SIMULATOR_SMOKE_ISOLATED_FONTS")) {
            namespace fs = std::filesystem;
            // The runner provides disposable copies; never mutate a user's SD tree.
            const auto* current = sdFontSystem.registry().findFamily(family);
            const std::string firstPath = "fs_" + current->files.front().path;
            fs::copy("fs_/fonts", "fs_/font-smoke-backup", fs::copy_options::recursive);
            sdFontSystem.releaseLoadedFont(renderer);
            // Budget failures must preserve selection, release partial faces,
            // and permit a subsequent valid load without stale renderer IDs.
            const auto originalBytes = fs::file_size(firstPath);
            fs::resize_file(firstPath, HalScalableFont::MaxFileBytes + 1);
            sdFontSystem.ensureLoaded(renderer);
            if (SETTINGS.getReaderFontId() != SETTINGS.getBuiltInReaderFontId() ||
                std::strcmp(SETTINGS.sdFontFamilyName, family) != 0)
              fail("Oversized TTF file did not preserve selection and fall back");
            fs::resize_file(firstPath, originalBytes);
            if (current->files.size() == 4) {
              for (const auto& face : current->files) fs::resize_file("fs_" + face.path, HalScalableFont::MaxFileBytes);
              sdFontSystem.ensureLoaded(renderer);
              if (SETTINGS.getReaderFontId() != SETTINGS.getBuiltInReaderFontId() ||
                  std::strcmp(SETTINGS.sdFontFamilyName, family) != 0)
                fail("Oversized TTF family did not preserve selection and fall back");
              for (const auto& face : current->files) {
                const fs::path target = "fs_" + face.path;
                const auto backup = fs::path("fs_/font-smoke-backup") / fs::relative(target, "fs_/fonts");
                fs::copy_file(backup, target, fs::copy_options::overwrite_existing);
              }
            }
            sdFontSystem.ensureLoaded(renderer);
            if (SETTINGS.getReaderFontId() != original) fail("TTF budget failure did not recover");
            sdFontSystem.releaseLoadedFont(renderer);
            {
              std::ofstream changed(firstPath, std::ios::binary | std::ios::app);
              changed.put('X');
            }
            sdFontSystem.markRegistryDirty();
            sdFontSystem.refreshIfDirty();  // A picker must not consume the active-font reload signal.
            sdFontSystem.ensureLoaded(renderer);
            if (SETTINGS.getReaderFontId() == original ||
                SETTINGS.getReaderFontId() == SETTINGS.getBuiltInReaderFontId())
              fail("TTF replacement did not change content identity");
            sdFontSystem.releaseLoadedFont(renderer);
            // Reproduce the source location without interpreting font metadata as a path.
            const fs::path sourceFolder = fs::path(firstPath).parent_path();
            const fs::path duplicateFolder = sourceFolder == fs::path("fs_/fonts")
                                                 ? fs::path("fs_/.fonts")
                                                 : fs::path("fs_/.fonts") / sourceFolder.filename();
            fs::create_directories(duplicateFolder);
            fs::copy_file(firstPath, duplicateFolder / "duplicate.ttf", fs::copy_options::overwrite_existing);
            constexpr const char* separateFamily = "TTF Smoke Separate Family";
            const fs::path separateFolder = fs::path("fs_/fonts") / separateFamily;
            fs::create_directories(separateFolder);
            fs::copy_file(firstPath, separateFolder / "same-metadata.ttf");
            sdFontSystem.markRegistryDirty();
            sdFontSystem.refreshIfDirty();
            if (!sdFontSystem.registry().findFamily(separateFamily)) fail("TTF folder name was ignored");
            FontInstaller installer(sdFontSystem.registry());
            if (installer.deleteFamily(family) != FontInstaller::Error::OK) fail("TTF family deletion failed");
            sdFontSystem.markRegistryDirty();
            sdFontSystem.ensureLoaded(renderer);
            sdFontSystem.refreshIfDirty();
            if (sdFontSystem.registry().findFamily(family) || SETTINGS.sdFontFamilyName[0])
              fail("Deleted TTF family reappeared from duplicate files");
            if (!sdFontSystem.registry().findFamily(separateFamily) ||
                !fs::exists(separateFolder / "same-metadata.ttf"))
              fail("Deleting TTF family removed a different folder with the same metadata");
            fs::remove_all("fs_/fonts");
            fs::rename("fs_/font-smoke-backup", "fs_/fonts");
            sdFontSystem.markRegistryDirty();
            std::snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", family);
            sdFontSystem.ensureLoaded(renderer);
            if (SETTINGS.getReaderFontId() != original) fail("Restored TTF content changed identity");
            LOG_INF("SMOKE", "TTF replacement, duplicate deletion and restoration passed");
          }
          LOG_INF("SMOKE", "TTF discovery, size reuse, dictionary and reload passed");
        }
        if (std::getenv("CROSSDINK_SIMULATOR_SMOKE_FONT_RECOVERY")) {
          // A catalog-only fixture: the detail allocation fails before the
          // deliberately invalid font bytes are opened.
          std::filesystem::create_directories("fs_/fonts/Recovery");
          if (!Storage.writeFile("/fonts/Recovery/Recovery_12.cpfont", "catalog fixture"))
            fail("Cannot create font recovery fixture");
          std::strcpy(SETTINGS.sdFontFamilyName, "Recovery");
          SETTINGS.legacySdFontSizeStep = UINT8_MAX;
          SETTINGS.readerFontPointSize = 12;
          int saves = 0;
          sdFontSystem.setSettingsPersistenceCallback([](void* ctx) { ++*static_cast<int*>(ctx); }, &saves);
          sdFontSystem.releaseForNetwork(renderer);
          // Model FontInstaller's direct catalog discovery and subsequent exit.
          sdFontSystem.registry().discover();
          sdFontSystem.releaseRegistry();
          if (sdFontSystem.registry().getFamilyCount() != 0) fail("Installer catalog survived release");
          sdFontSystem.ensureRegistry();
          const auto* summary = sdFontSystem.registry().findSummary("Recovery");
          if (!summary || !summary->files.empty()) fail("Recovery summary not lazy");
          const size_t available = ESP.getFreeHeap();
          if (available <= 4096) fail("Insufficient initial heap for recovery check");
          void* pressure = heap_caps_malloc(available - 4096, MALLOC_CAP_INTERNAL);
          if (!pressure) fail("Cannot inject font detail memory pressure");
          sdFontSystem.ensureLoaded(renderer);
          heap_caps_free(pressure);
          if (std::strcmp(SETTINGS.sdFontFamilyName, "Recovery") != 0 || saves != 0)
            fail("Temporary detail failure erased the reader selection");
          if (!summary->ensureDetails()) fail("Font details did not recover after memory pressure");
          sdFontSystem.ensureLoaded(renderer);
          if (std::strcmp(SETTINGS.sdFontFamilyName, "Recovery") != 0 || saves != 0)
            fail("Unreadable font file erased the reader selection");
          std::strcpy(SETTINGS.sdFontFamilyName, "Missing Recovery Family");
          sdFontSystem.ensureLoaded(renderer);
          if (SETTINGS.sdFontFamilyName[0] || saves != 1) fail("Truly missing family was not cleared");
          sdFontSystem.setSettingsPersistenceCallback(nullptr, nullptr);
          sdFontSystem.releaseRegistry();
          LOG_INF("SMOKE", "Simulator smoke test passed: font recovery");
          std::_Exit(0);
        }
#endif
        applyRequestedTheme();
        activityManager.goHome();
        queueStep("Home", SmokeStep::Home);
        break;

      case SmokeStep::Home:
        if (std::getenv("CROSSINK_SIMULATOR_SMOKE_BOOK_LOADING")) {
          RenderLock lock;
          BookLoadingFeedback feedback;
          feedback.start(millis());
          if (feedback.showIfDue(renderer)) fail("Fast book open showed loading feedback");
          // Simulate elapsed loading time without slowing normal smoke runs.
          feedback.start(millis() - BookLoadingFeedback::DELAY_MS);
          if (!feedback.showIfDue(renderer)) fail("Slow book open omitted loading feedback");
          if (feedback.showIfDue(renderer)) fail("Book loading feedback refreshed twice");
          LOG_INF("SMOKE", "Delayed book loading feedback passed");
        }
        activityManager.goToFileBrowser("/books");
        queueStep("File Browser", SmokeStep::FileBrowser);
        break;

      case SmokeStep::FileBrowser:
#if CROSSDINK_APP_CAP_TOUCH
        if (mappedInputManager.hasTouchHardware()) {
          buildFileBrowserInputScript();
          step = SmokeStep::ReaderInput;
          break;
        }
#endif
        activityManager.goToLibrary();
        queueStep("Library", SmokeStep::Library);
        break;

      case SmokeStep::FileBrowserSettings:
        activityManager.goToLibrary();
        queueStep("Library", SmokeStep::Library);
        break;

      case SmokeStep::Library: {
        // Rendering an error screen is not a successful Library smoke test.
        // The script supplies an isolated card with at least one EPUB.
        library::LibraryIndexFile shelf;
        const bool hasFixture = std::getenv("CROSSDINK_SIMULATOR_SMOKE_BOOK") != nullptr;
        const bool readable = shelf.open(library::libraryIndexPath());
        const bool populated = readable && (!hasFixture || shelf.bookCount() > 0);
        const uint16_t books = shelf.bookCount();
        shelf.close();
        if (!populated) fail("Library did not publish a readable populated index");
        constexpr char REFRESH_FIXTURE[] = "/books/library-refresh-smoke.txt";
        if (library::libraryIndexNeedsRefresh()) fail("Successful Library scan stayed dirty");
        if (libraryRefreshPass == 0) {
          libraryBaselineBooks = books;
          // Deliberately bypass invalidation to prove that a normal return visit
          // reuses the index instead of walking the card again. HalStorage
          // counts the write as a Library change, so record it as scanned.
          if (!Storage.writeFile(REFRESH_FIXTURE, "Library refresh smoke fixture"))
            fail("Cannot create Library fixture");
          Storage.noteLibraryScanned(Storage.libraryContentGeneration());
        } else if (libraryRefreshPass == 1) {
          if (books != libraryBaselineBooks) fail("Library rescanned an unchanged session");
          // Library reuse is keyed on the storage generation, not the index's
          // dirty flag; this is how a flow that bypassed HalStorage reports it.
          Storage.markLibraryContentChanged("smoke");
          library::invalidateLibraryIndex();
        } else if (libraryRefreshPass == 2) {
          if (books != libraryBaselineBooks + 1) fail("Library missed an invalidated addition");
          if (!Storage.remove(REFRESH_FIXTURE)) fail("Cannot delete Library fixture");
          library::invalidateLibraryIndex();
        } else if (books != libraryBaselineBooks) {
          fail("Library missed an invalidated deletion");
        }
        if (libraryRefreshPass++ < 3) {
          activityManager.goToLibrary();
          queueStep("Library cache reuse and invalidation", SmokeStep::Library);
          break;
        }
        LOG_INF("SMOKE", "Library reuse, addition and deletion refresh passed");
        if (mappedInputManager.hasHomeKey()) {
          renderer.setOrientation(GfxRenderer::Orientation::LandscapeCounterClockwise);
        }
        activityManager.goToSettings();
        queueStep(mappedInputManager.hasHomeKey() ? "Settings landscape" : "Settings", SmokeStep::Settings);
        break;
      }

      case SmokeStep::Settings:
        renderer.setOrientation(GfxRenderer::Orientation::Portrait);
        if (!mappedInputManager.hasTouchHardware()) {
          inputScript.clear();
          scriptIndex = 0;
          inputCompletionStep = SmokeStep::SideButtons;
          addTap(MappedInputManager::Button::Confirm);  // Reader tab
          addTap(MappedInputManager::Button::Confirm);  // Controls tab
          addTap(MappedInputManager::Button::Down);     // Power Button
          addTap(MappedInputManager::Button::Down);     // Front Buttons
          addTap(MappedInputManager::Button::Down);     // Side Buttons
          addTap(MappedInputManager::Button::Confirm);
          inputScript.push_back(render("Side Button Settings", 250));
          step = SmokeStep::ReaderInput;
          break;
        }
        [[fallthrough]];
      case SmokeStep::SideButtons:
        activityManager.replaceActivity(std::make_unique<ReaderOptionsActivity>(renderer, mappedInputManager));
        queueStep("Reader Options", SmokeStep::ReaderOptions);
        break;

      case SmokeStep::ReaderOptions:
        activityManager.replaceActivity(std::make_unique<EpubReaderDrawerActivity>(
            renderer, mappedInputManager, std::shared_ptr<Epub>{}, nullptr, 0.0f, 0, 0, false, false, false, false,
            false, false, false, false, true, true, 0, 0, 5, false));
        queueStep("Reader Menu", SmokeStep::ReaderMenu);
        break;

      case SmokeStep::ReaderMenu:
        activityManager.goToSleep();
        queueStep("Sleep", SmokeStep::Sleep);
        break;

      case SmokeStep::Sleep: {
        const char* bookPath = std::getenv("CROSSDINK_SIMULATOR_SMOKE_BOOK");
        if (bookPath == nullptr || bookPath[0] == '\0') {
          LOG_INF("SMOKE", "Skipping Reader step; CROSSDINK_SIMULATOR_SMOKE_BOOK is not set");
          step = SmokeStep::Reader;
          break;
        }
        if (!Storage.exists(bookPath)) {
          fail("Smoke test book is missing: %s", bookPath);
        }
        if (landscapeReaderRequested()) {
          SETTINGS.orientation = CrossPointSettings::LANDSCAPE_CCW;
          LOG_INF("SMOKE", "Opening smoke reader in landscape");
        }
        activityManager.goToReader(bookPath, true);
        queueStep("Reader", SmokeStep::Reader, 8);
        break;
      }

      case SmokeStep::Reader:
        verifyWakePowerReaderShortcut();
        verifyImageZoomDecode();
        if (!activityManager.isCurrentActivityNamed("EpubReader")) {
          buildReaderInputScript();
          step = SmokeStep::ReaderInput;
          break;
        }
        if (!EpubReaderCompletionSmokeTest::run(
                *static_cast<EpubReaderActivity*>(activityManager.simulatorCurrentActivity()))) {
          fail("EPUB completion shortcut regression");
        }
        queueStep("Completion shortcut returned Home", SmokeStep::CompletionReturnedHome);
        break;

      case SmokeStep::CompletionReturnedHome:
        if (!activityManager.isCurrentActivityNamed("Home")) fail("End-screen forward shortcut did not return Home");
        activityManager.goToReader(std::getenv("CROSSDINK_SIMULATOR_SMOKE_BOOK"), true);
        queueStep("Reader after completion shortcuts", SmokeStep::CompletionReaderRestored, 8);
        break;

      case SmokeStep::CompletionReaderRestored:
        buildReaderInputScript();
        step = SmokeStep::ReaderInput;
        break;

      case SmokeStep::ReaderInput:
        runReaderInputScript();
        break;

      case SmokeStep::CarouselHome:
        verifyCarouselCacheReturn();
        break;

      case SmokeStep::Done:
        if (SETTINGS.uiTheme == CrossPointSettings::LYRA_CAROUSEL && carouselCachePass == 0 &&
            std::getenv("CROSSDINK_SIMULATOR_SMOKE_BOOK")) {
          const RecentBook book = RECENT_BOOKS.getBooks().front();
          for (const char* path : {"/books/carousel-second.txt", "/books/carousel-third.txt"}) {
            if (!Storage.writeFile(path, "Carousel side cover fixture")) fail("Cannot create carousel fixture");
            RECENT_BOOKS.addOrUpdateBook(path, path, {}, {}, RecentBook::CoverState::Missing);
          }
          RECENT_BOOKS.addOrUpdateBook(book.path, book.title, book.author, book.coverBmpPath, book.coverState);
          SETTINGS.trackReadingStats = 1;
          activityManager.goHome();
          queueStep("Carousel return cache", SmokeStep::CarouselHome, 8);
          break;
        }
        LOG_INF("SMOKE", "Simulator smoke test passed");
        std::_Exit(0);
    }
  }

  static ScriptAction press(MappedInputManager::Button button) {
    return {ScriptActionType::Press, button, nullptr, 0, 0, 0};
  }

  static ScriptAction release(MappedInputManager::Button button) {
    return {ScriptActionType::Release, button, nullptr, 0, 0, 0};
  }

  static ScriptAction homeTap() {
    return {ScriptActionType::HomeTap, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction homeLongPress() {
    return {ScriptActionType::HomeLongPress, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction configureHomeButtonPowerLock() {
    return {ScriptActionType::ConfigureHomeButtonPowerLock, MappedInputManager::Button::Power, nullptr, 0, 0, 0};
  }

  static ScriptAction waitForPowerLongPress() {
    return {ScriptActionType::WaitForPowerLongPress, MappedInputManager::Button::Power, nullptr, 0, 0, 0};
  }

  static ScriptAction assertHomeButtonDisabled() {
    return {ScriptActionType::AssertHomeButtonDisabled, MappedInputManager::Button::Power, nullptr, 0, 0, 0};
  }

  static ScriptAction assertHomeButtonEnabled() {
    return {ScriptActionType::AssertHomeButtonEnabled, MappedInputManager::Button::Power, nullptr, 0, 0, 0};
  }

  static ScriptAction assertTouchscreenDisabled() {
    return {ScriptActionType::AssertTouchscreenDisabled, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction assertTouchscreenEnabled() {
    return {ScriptActionType::AssertTouchscreenEnabled, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction assertTtfProfileNative() {
    return {ScriptActionType::AssertTtfProfileNative, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction openSmokeBook() {
    return {ScriptActionType::OpenSmokeBook, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction disableReaderTouch() {
    return {ScriptActionType::DisableReaderTouch, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction enableReaderTouch() {
    return {ScriptActionType::EnableReaderTouch, MappedInputManager::Button::Back, nullptr, 0, 0, 0};
  }

  static ScriptAction render(const char* label, int framesToSettle = 3) {
    return {ScriptActionType::Render, MappedInputManager::Button::Back, label, framesToSettle, 0, 0};
  }

#if CROSSDINK_APP_CAP_TOUCH
  static ScriptAction touchDown(const int x, const int y) {
    return {ScriptActionType::TouchDown, MappedInputManager::Button::Back, nullptr, 0, x, y};
  }
  static ScriptAction touchMove(const int x, const int y) {
    return {ScriptActionType::TouchMove, MappedInputManager::Button::Back, nullptr, 0, x, y};
  }
  static ScriptAction touchRelease(const int x, const int y) {
    return {ScriptActionType::TouchRelease, MappedInputManager::Button::Back, nullptr, 0, x, y};
  }
  static ScriptAction assertActivity(const char* name) {
    return {ScriptActionType::AssertActivity, MappedInputManager::Button::Back, name, 0, 0, 0};
  }
  // A touch placed against the light drawer's handle: its height depends on the
  // theme and the book's title lines, so only the drawn drawer can locate it.
  static ScriptAction lightDrawer(ScriptAction action) {
    action.fromLightDrawerHandle = true;
    return action;
  }
  static int touchY(const ScriptAction& action) {
    if (!action.fromLightDrawerHandle) return action.y;
    if (!activityManager.isCurrentActivityNamed("FrontlightPanel")) fail("Light drawer touch without the drawer");
    return action.y +
           static_cast<FrontlightPanelActivity*>(activityManager.simulatorCurrentActivity())->simulatorHandleTop();
  }
#endif

  void addTap(MappedInputManager::Button button) {
    inputScript.push_back(press(button));
    inputScript.push_back(release(button));
  }

  void buildReaderInputScript() {
    inputScript.clear();
    scriptIndex = 0;
    inputCompletionStep = SmokeStep::Done;

    const int turns = pageTurnCount();
#if CROSSDINK_APP_CAP_TOUCH
    if (mappedInputManager.hasTouch()) {
      const int width = renderer.getScreenWidth();
      const int height = renderer.getScreenHeight();
      if (width <= 0 || height <= 0) fail("Touch smoke test has invalid screen dimensions");
      LOG_INF("SMOKE", "Running touch reader input script with %d page turn(s)", turns);
      const int tabY = height - 28;
      for (int i = 0; i < turns; ++i) {
        inputScript.push_back(touchDown(width * 5 / 6, height / 2));
        inputScript.push_back(touchRelease(width * 5 / 6, height / 2));
        inputScript.push_back(render("Reader after touch page forward", 4));
      }

      // Exercise the TTF edit path that replaces the active scalable font IDs:
      // Auto -> Native, switch tabs, then return to the current page.
#if CROSSDINK_SCALABLE_FONTS
      if (SETTINGS.sdFontFamilyName[0] != '\0' && sdFontSystem.isScalableFamily(SETTINGS.sdFontFamilyName)) {
        inputScript.push_back(touchDown(width / 2, height - 8));
        inputScript.push_back(touchMove(width / 2, height * 3 / 4));
        inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
        inputScript.push_back(render("Reader Menu opened for TTF Native transition", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(touchDown(width / (static_cast<int>(READER_DRAWER_TAB_COUNT) * 2), tabY));
        inputScript.push_back(touchRelease(width / (static_cast<int>(READER_DRAWER_TAB_COUNT) * 2), tabY));
        addTap(MappedInputManager::Button::Confirm);
        addTap(MappedInputManager::Button::Down);
        addTap(MappedInputManager::Button::Down);
        addTap(MappedInputManager::Button::Confirm);
        inputScript.push_back(render("TTF Rendering opened in reader drawer", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        addTap(MappedInputManager::Button::Confirm);
        inputScript.push_back(render("TTF Hinting choices opened in reader drawer", 3));
        addTap(MappedInputManager::Button::Down);
        addTap(MappedInputManager::Button::Confirm);
        inputScript.push_back(render("TTF Native hinting selected", 4));
        inputScript.push_back(assertTtfProfileNative());
        inputScript.push_back(touchDown(width / 2, tabY));
        inputScript.push_back(touchRelease(width / 2, tabY));
        inputScript.push_back(render("Reader Menu tab changed after TTF Native selection", 5));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        addTap(MappedInputManager::Button::Back);
        inputScript.push_back(render("Reader restored after TTF Native selection", 10));
        inputScript.push_back(assertActivity("EpubReader"));
        addTap(MappedInputManager::Button::PageForward);
        inputScript.push_back(render("Reader page turn after TTF Native selection", 5));
      }
#endif

      if (mappedInputManager.hasHomeKey()) {
        // Reader long-Power actions fire at the hold threshold. Their release
        // must not reach main.cpp's global shortcut route and run the same
        // action again. Repeat the gesture to verify the consumed release does
        // not leave the next one latched.
        inputScript.push_back(configureHomeButtonPowerLock());
        inputScript.push_back(press(MappedInputManager::Button::Power));
        inputScript.push_back(waitForPowerLongPress());
        inputScript.push_back(assertHomeButtonDisabled());
        inputScript.push_back(release(MappedInputManager::Button::Power));
        inputScript.push_back(assertHomeButtonDisabled());
        inputScript.push_back(press(MappedInputManager::Button::Power));
        inputScript.push_back(waitForPowerLongPress());
        inputScript.push_back(assertHomeButtonEnabled());
        inputScript.push_back(release(MappedInputManager::Button::Power));
        inputScript.push_back(assertHomeButtonEnabled());

        // X4 Pro reserves the top-edge swipe for its frontlight overlay and
        // moves the reader menu to the bottom edge.
        inputScript.push_back(touchDown(width / 2, 8));
        inputScript.push_back(touchMove(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Frontlight Panel opened from touch gesture", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        const Rect header = TouchHeaderBackButton::headerRect(renderer, mappedInputManager);
        inputScript.push_back(touchDown(header.x + header.width - 32, header.y + header.height / 2));
        inputScript.push_back(touchRelease(header.x + header.width - 32, header.y + header.height / 2));
        inputScript.push_back(render("Home opened by Frontlight Panel Home button", 4));
        inputScript.push_back(assertActivity("Home"));
        inputScript.push_back(openSmokeBook());
        inputScript.push_back(render("Reader reopened after Frontlight Panel Home button", 8));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(touchDown(width / 2, 8));
        inputScript.push_back(touchMove(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Frontlight Panel reopened after Home button", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(touchDown(20, height / 3));
        inputScript.push_back(touchMove(20, 8));
        inputScript.push_back(touchRelease(20, 8));
        inputScript.push_back(render("Frontlight Panel remains open after in-drawer swipe up", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(lightDrawer(touchDown(width / 2, 4)));
        inputScript.push_back(touchMove(width / 2, 8));
        inputScript.push_back(touchRelease(width / 2, 8));
        inputScript.push_back(render("Reader restored after Frontlight Panel handle drag up", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(touchDown(width / 2, 8));
        inputScript.push_back(touchMove(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Frontlight Panel reopened from touch gesture", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        // The fourth of six action-bar slots opens Global Settings through the real
        // FrontlightPanelActivity callback path.
        inputScript.push_back(lightDrawer(touchDown(width * 7 / 12, -29)));
        inputScript.push_back(lightDrawer(touchRelease(width * 7 / 12, -29)));
        inputScript.push_back(render("Global Settings opened from Frontlight Panel", 4));
        inputScript.push_back(assertActivity("Settings"));
        inputScript.push_back(touchDown(width / 2, height * 3 / 4));
        inputScript.push_back(touchMove(width / 2, height / 2));
        inputScript.push_back(touchRelease(width / 2, height / 2));
        inputScript.push_back(render("Global Settings remains open after interior swipe up", 4));
        inputScript.push_back(assertActivity("Settings"));
        inputScript.push_back(touchDown(width / 2, height - 8));
        inputScript.push_back(touchMove(width / 2, height * 3 / 4));
        inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
        inputScript.push_back(render("Reader restored after Settings bottom-edge swipe", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(touchDown(width / 2, 8));
        inputScript.push_back(touchMove(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Frontlight Panel reopened after Global Settings", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(lightDrawer(touchDown(width / 4, -29)));
        inputScript.push_back(lightDrawer(touchRelease(width / 4, -29)));
        inputScript.push_back(render("Sync dialog opened from Frontlight Panel", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(touchDown(width / 2, height - 60));
        inputScript.push_back(touchRelease(width / 2, height - 60));
        inputScript.push_back(render("Reader restored after dismissing Frontlight sync dialog", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(homeLongPress());
        inputScript.push_back(render("Reader Menu opened from simulated Home key hold", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(touchDown(width / 2, height / 2 + 24));
        inputScript.push_back(touchRelease(width / 2, height / 2 + 24));
        inputScript.push_back(render("Reader Font opened from touch reader menu", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(homeTap());
        inputScript.push_back(render("Reader Menu root restored by simulated Home key tap", 8));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(homeTap());
        inputScript.push_back(render("Reader restored by simulated Home key tap at drawer root", 8));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(homeLongPress());
        inputScript.push_back(render("Reader Menu reopened from simulated Home key hold", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(touchDown(width / 2, height * 3 / 4));
        inputScript.push_back(touchMove(width / 2, height - 8));
        inputScript.push_back(touchRelease(width / 2, height - 8));
        inputScript.push_back(render("Reader Menu remains open after in-drawer swipe down", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(touchDown(width / 2, height / 2 - 14));
        inputScript.push_back(touchMove(width / 2, height - 8));
        inputScript.push_back(touchRelease(width / 2, height - 8));
        inputScript.push_back(render("Reader restored after Reader Menu handle drag down", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(disableReaderTouch());
        inputScript.push_back(homeLongPress());
        inputScript.push_back(render("Reader Menu opened from Home key hold with touch disabled", 4));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
        inputScript.push_back(touchDown(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Reader restored after Home key menu with touch disabled", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(homeTap());
        inputScript.push_back(render("Home opened from simulated Home key tap", 8));
        inputScript.push_back(assertActivity("Home"));
        inputScript.push_back(enableReaderTouch());
        inputScript.push_back(openSmokeBook());
        inputScript.push_back(render("Reader reopened after simulated Home key tap", 8));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(touchDown(width / 2, height - 8));
        inputScript.push_back(touchMove(width / 2, height * 3 / 4));
        inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
      } else {
        // Sticky uses the same vertical gesture split as X4 Pro: swipe down
        // opens reader details/actions and swipe up opens the bottom menu.
        inputScript.push_back(touchDown(width / 2, 8));
        inputScript.push_back(touchMove(width / 2, height / 4));
        inputScript.push_back(touchRelease(width / 2, height / 4));
        inputScript.push_back(render("Sticky Reader Details opened from touch gesture", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(touchDown(20, height / 3));
        inputScript.push_back(touchMove(20, 8));
        inputScript.push_back(touchRelease(20, 8));
        inputScript.push_back(render("Sticky Reader Details remains open after in-drawer swipe up", 4));
        inputScript.push_back(assertActivity("FrontlightPanel"));
        inputScript.push_back(touchDown(width / 2, height * 3 / 4));
        inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
        inputScript.push_back(render("Reader restored after Sticky details outside tap", 4));
        inputScript.push_back(assertActivity("EpubReader"));
        inputScript.push_back(touchDown(width / 2, height - 8));
        inputScript.push_back(touchMove(width / 2, height * 3 / 4));
        inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
      }
      inputScript.push_back(render("Reader Menu opened from touch gesture", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));

      // Touch every bottom-drawer tab slot, then dismiss from its handle.
      for (int tab = 0; tab < static_cast<int>(READER_DRAWER_TAB_COUNT); ++tab) {
        const int tabX = width * (tab * 2 + 1) / (static_cast<int>(READER_DRAWER_TAB_COUNT) * 2);
        inputScript.push_back(touchDown(tabX, tabY));
        inputScript.push_back(touchRelease(tabX, tabY));
        inputScript.push_back(render("Touch Reader Menu tab", 3));
        inputScript.push_back(assertActivity("EpubReaderDrawer"));
      }

      const int moreTabX = width / 2;
      const int drawerTop = height / 2;
      constexpr int rootRowStep = 60;
      constexpr int rootRowCenterOffset = 31;
      inputScript.push_back(touchDown(moreTabX, tabY));
      inputScript.push_back(touchRelease(moreTabX, tabY));
      inputScript.push_back(render("Touch Reader Menu More tab", 3));
      inputScript.push_back(touchDown(width / 2, drawerTop + rootRowStep + rootRowCenterOffset));
      inputScript.push_back(touchRelease(width / 2, drawerTop + rootRowStep + rootRowCenterOffset));
      inputScript.push_back(render("Touch Reader Go to Percent pane", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));
      inputScript.push_back(touchDown(20, drawerTop + 26));
      inputScript.push_back(touchRelease(20, drawerTop + 26));
      inputScript.push_back(render("Touch Reader More tab restored", 3));
      inputScript.push_back(touchDown(width / 2, drawerTop + rootRowStep * 3 + rootRowCenterOffset));
      inputScript.push_back(touchRelease(width / 2, drawerTop + rootRowStep * 3 + rootRowCenterOffset));
      inputScript.push_back(render("Touch Reader Auto Page Turn pane", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));
      inputScript.push_back(touchDown(20, drawerTop + 26));
      inputScript.push_back(touchRelease(20, drawerTop + 26));
      inputScript.push_back(render("Touch Reader More tab restored", 3));
      inputScript.push_back(touchDown(width / 2, height * 3 / 4));
      inputScript.push_back(touchMove(width / 2, height - 8));
      inputScript.push_back(touchRelease(width / 2, height - 8));
      inputScript.push_back(render("Reader Menu remains open after in-drawer swipe down", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));
      inputScript.push_back(touchDown(width / 2, drawerTop - 14));
      inputScript.push_back(touchRelease(width / 2, drawerTop - 14));
      inputScript.push_back(render("Reader restored after drawer handle tap", 4));
      inputScript.push_back(assertActivity("EpubReader"));

      inputScript.push_back(touchDown(width / 2, height - 8));
      inputScript.push_back(touchMove(width / 2, height * 3 / 4));
      inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
      inputScript.push_back(render("Reader Menu reopened for bottom-edge Home gesture", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));
      inputScript.push_back(touchDown(width / 2, height * 3 / 4));
      inputScript.push_back(touchMove(width / 2, height / 2 + 8));
      inputScript.push_back(touchRelease(width / 2, height / 2 + 8));
      inputScript.push_back(render("Reader Menu remains open after interior swipe up", 4));
      inputScript.push_back(assertActivity("EpubReaderDrawer"));
      inputScript.push_back(touchDown(width / 2, height - 8));
      inputScript.push_back(touchMove(width / 2, height * 3 / 4));
      inputScript.push_back(touchRelease(width / 2, height * 3 / 4));
      inputScript.push_back(render("Home opened from Reader Menu bottom-edge swipe", 6));
      inputScript.push_back(assertActivity("Home"));
      return;
    }
#endif
    for (int i = 0; i < turns; i++) {
      addTap(MappedInputManager::Button::PageForward);
      inputScript.push_back(render("Reader after page forward", 4));
    }

    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("Reader Menu opened from EPUB", 4));

    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("Reader Menu first row focused", 3));

    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("Reader Font opened from Reader Menu", 4));

    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("Font Size selected", 3));

    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("Font Size choices opened", 3));

#if CROSSDINK_APP_READER_SAMPLE_PREVIEW
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("C3 font size paragraph preview", 4));
#endif

    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("Reader Font after closing Font Size", 4));

#if CROSSDINK_APP_READER_SAMPLE_PREVIEW
    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("C3 font family picker", 4));
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("C3 font family paragraph preview", 4));
    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("C3 reader font restored", 3));
#endif

    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("Reader Menu tab focus restored", 4));

#if CROSSDINK_APP_READER_SAMPLE_PREVIEW
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("C3 spacing paragraph preview", 4));
    addTap(MappedInputManager::Button::Confirm);
    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("C3 line spacing adjusted", 4));
    addTap(MappedInputManager::Button::Back);
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("C3 word spacing adjusted", 4));
    addTap(MappedInputManager::Button::Back);
    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("C3 font tab restored", 3));
#endif

    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("Reader Menu advanced to next tab", 4));

#if CROSSDINK_APP_READER_SAMPLE_PREVIEW
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    inputScript.push_back(render("C3 margin paragraph preview", 4));
    addTap(MappedInputManager::Button::Confirm);
    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("C3 vertical margin adjusted", 4));
    addTap(MappedInputManager::Button::Back);
    addTap(MappedInputManager::Button::Down);
    addTap(MappedInputManager::Button::Confirm);
    addTap(MappedInputManager::Button::Down);
    inputScript.push_back(render("C3 horizontal margin adjusted", 4));
    addTap(MappedInputManager::Button::Back);
    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("C3 layout tab restored", 3));
#endif

    addTap(MappedInputManager::Button::Back);
    inputScript.push_back(render("Reader after closing Reader Menu", 4));

    LOG_INF("SMOKE", "Running reader input script with %d page turn(s)", turns);
  }

#if CROSSDINK_APP_CAP_TOUCH
  void buildFileBrowserInputScript() {
    inputScript.clear();
    scriptIndex = 0;
    inputCompletionStep = SmokeStep::FileBrowserSettings;

    if (mappedInputManager.hasHomeKey()) {
      const int width = renderer.getScreenWidth();
      const int height = renderer.getScreenHeight();
      inputScript.push_back(touchDown(width / 2, 8));
      inputScript.push_back(touchMove(width / 2, height / 4));
      inputScript.push_back(touchRelease(width / 2, height / 4));
      inputScript.push_back(render("Frontlight Panel opened outside Reader", 4));
      inputScript.push_back(assertActivity("FrontlightPanel"));
      inputScript.push_back(touchDown(width * 9 / 10, height / 2));
      inputScript.push_back(touchRelease(width * 9 / 10, height / 2));
      inputScript.push_back(render("Reader touchscreen disabled from Frontlight Panel outside Reader", 4));
      inputScript.push_back(assertActivity("FrontlightPanel"));
      inputScript.push_back(touchDown(width / 2, height - 60));
      inputScript.push_back(touchRelease(width / 2, height - 60));
      inputScript.push_back(render("File Browser restored after disabling reader touchscreen", 4));
      inputScript.push_back(assertActivity("FileBrowser"));
      inputScript.push_back(assertTouchscreenDisabled());
      inputScript.push_back(touchDown(width / 2, 8));
      inputScript.push_back(touchMove(width / 2, height / 4));
      inputScript.push_back(touchRelease(width / 2, height / 4));
      inputScript.push_back(render("Frontlight Panel reopened outside Reader", 4));
      inputScript.push_back(assertActivity("FrontlightPanel"));
      inputScript.push_back(touchDown(width * 9 / 10, height / 2));
      inputScript.push_back(touchRelease(width * 9 / 10, height / 2));
      inputScript.push_back(render("Reader touchscreen enabled from Frontlight Panel outside Reader", 4));
      inputScript.push_back(assertActivity("FrontlightPanel"));
      inputScript.push_back(touchDown(width / 2, height - 60));
      inputScript.push_back(touchRelease(width / 2, height - 60));
      inputScript.push_back(render("File Browser restored after enabling reader touchscreen", 4));
      inputScript.push_back(assertActivity("FileBrowser"));
      inputScript.push_back(assertTouchscreenEnabled());
    }

    const Rect header = TouchHeaderBackButton::headerRect(renderer, mappedInputManager);
    const auto backLayout = TouchHeaderBackButton::layout(header);
    const int x = header.x + header.width - backLayout.iconRect.width / 2;
    const int y = backLayout.iconRect.y + backLayout.iconRect.height / 2;
    inputScript.push_back(touchDown(x, y));
    inputScript.push_back(touchRelease(x, y));
    inputScript.push_back(render("File Browser Settings opened from header shortcut", 4));
    inputScript.push_back(assertActivity("FileBrowserSettings"));
    const int rowY = header.y + header.height + 32;
    inputScript.push_back(touchDown(renderer.getScreenWidth() / 2, rowY));
    inputScript.push_back(touchRelease(renderer.getScreenWidth() / 2, rowY));
    inputScript.push_back(render("File Browser Settings toggle without row highlight", 4));
    inputScript.push_back(assertActivity("FileBrowserSettings"));
  }
#endif

  void runReaderInputScript() {
    if (scriptIndex >= inputScript.size()) {
      step = inputCompletionStep;
      return;
    }

    const auto& action = inputScript[scriptIndex++];
    switch (action.type) {
      case ScriptActionType::Press:
        mappedInputManager.simulatorInjectPress(action.button);
        break;
      case ScriptActionType::Release:
        mappedInputManager.simulatorInjectRelease(action.button);
        break;
      case ScriptActionType::HomeTap:
        simulatorHomeKeyInput.injectTap();
        break;
      case ScriptActionType::HomeLongPress:
        simulatorHomeKeyInput.injectLongPress();
        break;
      case ScriptActionType::ConfigureHomeButtonPowerLock:
        SETTINGS.homeButtonInReaderEnabled = 1;
        SETTINGS.shortPwrBtn = CrossPointSettings::SHORT_PWRBTN::TOGGLE_HOME_BUTTON_IN_READER;
        SETTINGS.longPwrBtn = CrossPointSettings::SHORT_PWRBTN::TOGGLE_HOME_BUTTON_IN_READER;
        break;
      case ScriptActionType::WaitForPowerLongPress:
        if (mappedInputManager.getHeldTime() < SETTINGS.getPowerButtonLongPressDuration()) {
          --scriptIndex;
        }
        break;
      case ScriptActionType::AssertHomeButtonDisabled:
        if (SETTINGS.homeButtonInReaderEnabled) fail("Long Power did not disable the Home button");
        break;
      case ScriptActionType::AssertHomeButtonEnabled:
        if (!SETTINGS.homeButtonInReaderEnabled) fail("Long Power did not enable the Home button");
        break;
      case ScriptActionType::AssertTouchscreenDisabled:
        if (!SETTINGS.disableReaderTouchscreen) fail("Expected reader touchscreen to be disabled");
        break;
      case ScriptActionType::AssertTouchscreenEnabled:
        if (SETTINGS.disableReaderTouchscreen) fail("Expected reader touchscreen to be enabled");
        break;
      case ScriptActionType::AssertTtfProfileNative:
#if CROSSDINK_SCALABLE_FONTS
        if (TTF_RENDER_PROFILES.profileFor(SETTINGS.sdFontFamilyName).hinting != 1) {
          fail("Expected active TTF profile to use native hinting");
        }
#endif
        break;
      case ScriptActionType::OpenSmokeBook: {
        const char* bookPath = std::getenv("CROSSDINK_SIMULATOR_SMOKE_BOOK");
        if (bookPath == nullptr || bookPath[0] == '\0') fail("Smoke test book path is missing");
        activityManager.goToReader(bookPath, true);
        break;
      }
      case ScriptActionType::DisableReaderTouch:
        SETTINGS.disableReaderTouchscreen = true;
        break;
      case ScriptActionType::EnableReaderTouch:
        SETTINGS.disableReaderTouchscreen = false;
        break;
      case ScriptActionType::TouchDown:
#if CROSSDINK_APP_CAP_TOUCH
        mappedInputManager.simulatorInjectTouchDown(action.x, touchY(action));
#endif
        break;
      case ScriptActionType::TouchMove:
#if CROSSDINK_APP_CAP_TOUCH
        mappedInputManager.simulatorInjectTouchMove(action.x, touchY(action));
#endif
        break;
      case ScriptActionType::TouchRelease:
#if CROSSDINK_APP_CAP_TOUCH
        mappedInputManager.simulatorInjectTouchRelease(action.x, touchY(action));
#endif
        break;
      case ScriptActionType::AssertActivity:
        if (!activityManager.isCurrentActivityNamed(action.label)) fail("Expected current activity: %s", action.label);
        break;
      case ScriptActionType::Render:
        queueStep(action.label, SmokeStep::ReaderInput, action.settleFrames);
        break;
    }
  }
};

SimulatorSmokeTest smokeTest;

}  // namespace

void runSimulatorSmokeTestTick() { smokeTest.tick(); }

#endif
