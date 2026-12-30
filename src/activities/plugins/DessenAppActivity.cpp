#if CROSSPOINT_DESSEN_APPS
#include "DessenAppActivity.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_random.h>
#include <sdk/dessen_abi.h>

#include <utility>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/Toast.h"
#include "components/UiAppHelpers.h"
#include "network/WifiBackgroundJoin.h"
#include "util/DessenPathPolicy.h"
#include "util/HomeApps.h"

namespace fui = freeink::ui;

namespace {
constexpr unsigned long FORCE_QUIT_HOLD_MS = 1000;
// Where a header's back button is. Held, it leaves the app (a Home launcher: for the built-in
// Home), also an app that never waits for input on a reader whose Home key does something else.
constexpr int LEAVE_CORNER_WIDTH = 88;
constexpr int LEAVE_CORNER_HEIGHT = 72;
// Yield to firmware input regularly even if an app never waits for an event;
// the next loop requests another pass.
constexpr uint32_t STEP_BUDGET = 50000;
constexpr int MAX_STEPS_PER_RENDER = 4;

dessen::FreeInkHost::Swipe appSwipe(const MappedInputManager::SwipeDir direction) {
  switch (direction) {
    case MappedInputManager::SwipeDir::Up:
      return dessen::FreeInkHost::SwipeUp;
    case MappedInputManager::SwipeDir::Down:
      return dessen::FreeInkHost::SwipeDown;
    case MappedInputManager::SwipeDir::Left:
      return dessen::FreeInkHost::SwipeLeft;
    case MappedInputManager::SwipeDir::Right:
      return dessen::FreeInkHost::SwipeRight;
    case MappedInputManager::SwipeDir::None:
      break;
  }
  return dessen::FreeInkHost::SwipeNone;
}
}  // namespace

DessenAppActivity::DessenAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appPath,
                                     const bool homeLauncher, const HalDisplay::RefreshMode firstRefresh)
    : Activity("DessenApp", renderer, mappedInput),
      appPath(std::move(appPath)),
      homeLauncher(homeLauncher),
      firstRefresh(firstRefresh),
      uiTarget(makeUiTarget(renderer)) {}

bool DessenAppActivity::loadApp() {
  HalFile file;
  // goHome() has just checked a launcher; any other path comes from an app or the Plugins list.
  if (!homeLauncher && !isInstalledDessenApp(appPath)) return false;
  if (!Storage.openFileForRead("DSN", appPath, file)) return false;
  const size_t size = file.fileSize();
  uint32_t header[2] = {};  // magic and memory size; host.load() checks the whole header
  file.read(header, sizeof(header));
  const uint32_t memSize = header[1];
  if (memSize >= size && memSize <= MAX_APP_MEMORY) memory = makePsramByteBufferNoThrow(memSize);
  const bool read = memory && file.seek(0) && file.read(memory.get(), size) == static_cast<int>(size);
  file.close();
  if (!read || !host.load(memory.get(), static_cast<uint32_t>(size), memSize)) {
    LOG_ERR("DSN", "Cannot load %s: file %u bytes, wants %u, %s", appPath.c_str(), static_cast<unsigned>(size),
            static_cast<unsigned>(memSize), read ? "bad header" : "not read");
    return false;
  }
  host.setRandom(esp_random);
  host.setPsram(true);
  const std::string appDir = appPath.substr(0, appPath.rfind('/'));
  services = makeUniqueNoThrow<CrosspointServices>(appDir.substr(appDir.rfind('/') + 1), appDir, renderer, mappedInput);
  if (!services || !services->ready()) {
    LOG_ERR("DSN", "OOM: services");
    return false;
  }
  host.setServices(services.get());
  return true;
}

void DessenAppActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    loaded = loadApp();
  }
  if (loaded)
    requestUpdate();
  else
    leaveApp(/*failed=*/true);
}

void DessenAppActivity::releaseGuest() {
  loaded = false;
  frameStored = false;
  savedFrame.reset();
  host.setServices(nullptr);
  services.reset();
  memory.reset();
}

void DessenAppActivity::onExit() {
  releaseGuest();
  if (startedWifi) wifi_background_join::stop();
  Activity::onExit();
}

void DessenAppActivity::leaveApp(const bool failed) {
  {
    RenderLock lock;
    releaseGuest();
    if (failed) Toast::show(renderer, tr(STR_APP_FAILED));
  }
  // The next screen may draw at once and wipe the message: loop() leaves when the toast is over.
  leaveAfterToast = failed;
  if (failed) return;
  if (homeLauncher)
    activityManager.goHome(HomeMenuItem::NONE, HalDisplay::FAST_REFRESH, /*builtIn=*/true);
  else
    finish();
}

void DessenAppActivity::showFrame() {
  if (!savedFrame) savedFrame = makePsramByteBufferNoThrow(renderer.getBufferSize());
  if (savedFrame) {
    memcpy(savedFrame.get(), renderer.getFrameBuffer(), renderer.getBufferSize());
    frameStored = true;
  }
  renderer.displayBuffer(std::exchange(firstRefresh, HalDisplay::FAST_REFRESH));
}

void DessenAppActivity::openKeyboard() {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, services->keyboardPrompt());
  if (!keyboard) {
    LOG_ERR("DSN", "OOM: keyboard");
    RenderLock lock;
    services->cancelText();
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    RenderLock lock;
    if (!services) return;
    const auto* text = std::get_if<KeyboardResult>(&result.data);
    if (result.isCancelled || !text)
      services->cancelText();
    else
      services->deliverText(text->text.c_str());
  });
}

// The app ended by asking for a firmware screen or another app. goTo* and
// replaceActivity() replace this screen, so there is nothing to finish.
void DessenAppActivity::openLaunchTarget() {
  {
    RenderLock lock;  // the destination and its path are stored on the host, not in guest memory
    releaseGuest();
  }
  switch (host.launch()) {
    case dessen::Launch::Reader:
      if (!dessenpath::allowed(host.launchPath(), "", false, DSN_BOOK_PATH_MAX) || !Storage.exists(host.launchPath()))
        return leaveApp();
      return onSelectBook(host.launchPath());
    case dessen::Launch::App: {
      auto app = makeUniqueNoThrow<DessenAppActivity>(renderer, mappedInput, host.launchPath());
      if (!app) return leaveApp(/*failed=*/true);
      return activityManager.replaceActivity(std::move(app));
    }
    case dessen::Launch::Settings:
      return activityManager.goToSettings();
    case dessen::Launch::Home:
      switch (host.launchHomeDest()) {
        case DSN_HOME_SETTINGS:
          return activityManager.goToSettings();
        case DSN_HOME_LIBRARY:
          if (!activityManager.goToLibrary()) leaveApp();
          return;
        case DSN_HOME_PLUGINS:
          return activityManager.goToPlugins();
        case DSN_HOME_OPDS:
          return activityManager.goToBrowser();
        case DSN_HOME_TRANSFER:
          return activityManager.goToFileTransfer();
        default:
          return activityManager.goToFileBrowser();
      }
    case dessen::Launch::Browser:
      return activityManager.goToFileBrowser();
    case dessen::Launch::None:
      return leaveApp();
  }
}

void DessenAppActivity::loop() {
  if (!loaded) {
    if (leaveAfterToast && !Toast::holding()) leaveApp();
    return;
  }
  using Button = MappedInputManager::Button;
  if (mappedInput.isPressed(Button::Back) && mappedInput.getHeldTime() >= FORCE_QUIT_HOLD_MS) {
    LOG_INF("DSN", "Force quit: %s", appPath.c_str());
    mappedInput.suppressNextBackRelease();
    leaveApp();
    return;
  }

  fui::InputSnapshot snap = touchSnapshotFrom(mappedInput);
  if (snap.longPress) {
    const fui::Rect safe = uiTarget.deviceContext().safeRect();
    if (fui::Rect{safe.x, safe.y, LEAVE_CORNER_WIDTH, LEAVE_CORNER_HEIGHT}.contains(snap.touchX, snap.touchY)) {
      leaveApp();
      return;
    }
  }
  snap.confirm = mappedInput.wasReleased(Button::Confirm);
  snap.back = mappedInput.wasReleased(Button::Back);
  const bool left = mappedInput.wasReleased(Button::Left);
  const bool right = mappedInput.wasReleased(Button::Right);
  snap.prev = left || mappedInput.wasReleased(Button::Up);
  snap.next = right || mappedInput.wasReleased(Button::Down);
  // A swipe is its own event, so an app can move a selection with the page keys
  // and scroll with a swipe.
  const auto swipe = appSwipe(mappedInput.wasSwipe());

  dessen::State state;
  {
    RenderLock lock;
    state = host.state();
    if (state == dessen::State::Busy) {
      if (services->wantsKeyboard()) {
        lock.unlock();
        openKeyboard();
        return;
      }
      // Blocking work uses the loop stack. Keep the render task out of poll().
      if (services->serviceAsyncWork()) requestUpdate();
      startedWifi = services->startedWifi();
      const bool home = services->takeHome();
      lock.unlock();
      if (home && !homeLauncher) onGoHome();
      return;
    }
    if (state == dessen::State::Waiting) {
      if (snap.touchReleased && services->isBackTap(snap.touchX, snap.touchY)) {
        snap.back = true;
        snap.touchReleased = false;
      }
      // The Back that stopped a download, now the app waits: it does what Back does.
      if (services->takeBack()) snap.back = true;
      if (snap.confirm || snap.back || snap.prev || snap.next || (snap.touchReleased && snap.touchX >= 0) ||
          swipe != dessen::FreeInkHost::SwipeNone) {
        pendingInput = snap;
        pendingSwipe = swipe;
        // Both key pairs arrive as prev/next; tell the app which pair it was.
        if (snap.prev ? left : right) host.markSideways();
        requestUpdate();
      }
      return;
    }
  }

  switch (state) {
    case dessen::State::Launch:
      openLaunchTarget();
      break;
    case dessen::State::Faulted:
      LOG_ERR("DSN", "App fault at 0x%08x (pc 0x%08x): %s", static_cast<unsigned>(host.vm().fault_addr),
              static_cast<unsigned>(host.vm().pc), appPath.c_str());
      leaveApp(/*failed=*/true);
      break;
    case dessen::State::Exited:
      leaveApp();
      break;
    default:
      requestUpdate();  // Running
      break;
  }
}

void DessenAppActivity::render(RenderLock&&) {
  if (!loaded || host.state() == dessen::State::Launch) return;
  // Carries the board's bezel insets for the current rotation; the app draws inside them.
  const fui::DeviceContext device = uiTarget.deviceContext();
  const uint64_t executed = host.vm().icount;
  dessen::State state = dessen::State::Running;
  for (int i = 0; i < MAX_STEPS_PER_RENDER && state == dessen::State::Running; i++) {
    state = host.step(uiTarget, device, pendingInput, pendingSwipe, STEP_BUDGET);
    pendingInput = fui::InputSnapshot{};
    pendingSwipe = dessen::FreeInkHost::SwipeNone;
    if (host.takeRefreshRequest()) {
      // The Back that stopped a download comes next: the screen it leads to is
      // the one shown, with one refresh; a frame before it is held back.
      frameHeld = services->backPending();
      if (!frameHeld) showFrame();
    }
  }
  if (frameHeld && !services->backPending() && state == dessen::State::Waiting) {
    frameHeld = false;
    showFrame();
  } else if (frameStored && host.vm().icount == executed) {
    // The app is parked and did not run: a screen over it closed and
    // ActivityManager asked for a repaint.
    memcpy(renderer.getFrameBuffer(), savedFrame.get(), renderer.getBufferSize());
    renderer.displayBuffer();
  }
}

#endif  // CROSSPOINT_DESSEN_APPS
