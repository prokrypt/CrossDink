#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <FreeInkUIGfxRenderer.h>
#include <Memory.h>
#include <freeink/DessenFreeInk.h>

#include <atomic>
#include <memory>
#include <string>

#include "CrosspointServices.h"
#include "activities/Activity.h"

// Runs one dessen app (a sandboxed RV32IM binary, <plugin dir>/app.bin)
// full-screen. The app draws through the same FreeInkUI target as the
// firmware's own screens and receives confirm/back/prev/next/tap/swipe events.
// Holding Back for a second always leaves, so an app cannot trap the user.
class DessenAppActivity final : public Activity {
 public:
  // homeLauncher: the app is the Home screen (Settings > Home Launcher), so Home
  // stays in it, and a hold on Back or on its top-left corner opens the built-in Home.
  DessenAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appPath,
                    bool homeLauncher = false, HalDisplay::RefreshMode firstRefresh = HalDisplay::FAST_REFRESH);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // The app computes, or waits for work loop() does: no idle wait in between.
  bool skipLoopDelay() override {
    return loaded && (host.state() == dessen::State::Running || host.state() == dessen::State::Busy);
  }
  bool usesWifi() const override { return startedWifi; }
  bool sharesWifiWithRemote() const override { return true; }
  bool isHomeActivity() const override { return homeLauncher; }
  bool handleHomeGesture() override { return homeLauncher; }
  bool isUsableBootScreen() const override { return false; }
  bool allowGlobalHomeSwipeGesture() const override { return false; }
  bool allowFrontlightPanelGesture() const override { return frameStored; }

 private:
  // The app's image header says how much memory it wants: one fixed block, and
  // nothing else is allocated for it while it runs.
  static constexpr uint32_t MAX_APP_MEMORY = 4u * 1024 * 1024;

  bool loadApp();
  void releaseGuest();  // caller holds RenderLock
  void leaveApp(bool failed = false);
  void openLaunchTarget();
  void openKeyboard();
  void showFrame();  // the app's frame to the panel, and kept for overlays

  const std::string appPath;
  const bool homeLauncher;
  HalDisplay::RefreshMode firstRefresh;
  freeink::ui::GfxRendererTarget uiTarget;
  HeapByteBuffer memory;
  // host, pendingInput: written by the render task and by loop() under RenderLock.
  dessen::FreeInkHost host;
  freeink::ui::InputSnapshot pendingInput{};
  dessen::FreeInkHost::Swipe pendingSwipe = dessen::FreeInkHost::SwipeNone;
  std::unique_ptr<CrosspointServices> services;
  bool loaded = false;
  bool leaveAfterToast = false;  // the app failed: its toast is up, then loop() leaves
  bool startedWifi = false;
  // The app's last frame. A parked app cannot redraw, so this restores it when a
  // screen pushed over the app (frontlight panel, keyboard) closes.
  HeapByteBuffer savedFrame;
  std::atomic<bool> frameStored{false};
  // A frame the app refreshed while the Back that stopped its download was
  // on the way: kept off the panel, shown only if that Back draws nothing.
  bool frameHeld = false;
};

#endif  // CROSSPOINT_DESSEN_APPS
