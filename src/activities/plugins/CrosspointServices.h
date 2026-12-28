#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <freeink/DessenServices.h>

#include <cstdint>
#include <memory>
#include <string>

#include "DessenReadingStats.h"

class GfxRenderer;
class MappedInputManager;

namespace freeink::content {
class Crypto;
}

// Firmware implementation of the dessen capability services: the thin adapter
// between the sandbox's syscall ABI and the firmware's own C++ APIs
// (WolfsslCrypto, HalStorage, the board HALs, HttpDownloader, bookkey). It
// performs no crypto or I/O of its own.
//
// Threading: synchronous calls (crypto, storage, board, time) run inline on the
// render task where the app's step() executes. The blocking calls (network, RSA
// keygen, keyboard entry) must not run there, so they are queued: the service
// returns kPending, serviceAsyncWork() runs the work on the loop task, and
// poll() reports completion back to the render task. At most one async op is
// outstanding, matching the VM.
class CrosspointServices final : public dessen::Services {
 public:
  // `appName` scopes device_id; `appDir` is the plugin folder.
  CrosspointServices(std::string appName, std::string appDir, GfxRenderer& renderer, MappedInputManager& input);
  ~CrosspointServices() override;
  bool ready() const { return crypto_ != nullptr; }

  // ---- core ----
  uint32_t timeNow() override;
  int clock(uint8_t* out) override;
  bool randomBytes(uint8_t* out, uint32_t n) override;
  int deviceId(char* out, uint32_t cap) override;
  int locale(char* out, uint32_t cap) override;
  // ---- storage ----
  int fsRead(const char* path, uint8_t* out, uint32_t cap) override;
  int fsReadAt(const char* path, uint32_t offset, uint8_t* out, uint32_t cap) override;
  int fsWrite(const char* path, const uint8_t* data, uint32_t n) override;
  int fsList(const char* path, char* out, uint32_t cap) override;
  int fsDelete(const char* path) override;
  int fsAppDir(char* out, uint32_t cap) override;
  int keystore(const char* path, const uint8_t* key, uint32_t n, uint32_t expires) override;
  int imageConvert(const char* src, const char* dest, uint32_t height) override;
  // ---- launcher / home ----
  int recents(char* out, uint32_t cap) override;
  int recentShelf(uint32_t first, uint32_t count, char* out, uint32_t cap) override;
  int bookProgress(const char* path) override;
  int bookCover(const char* path, uint32_t height, uint8_t* out, uint32_t cap) override;
  // ---- crypto (all wrap freeink::content::Crypto) ----
  int hash(int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int aesCbc(int flags, const uint8_t* keyiv, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int rsaEncrypt(const uint8_t* cert, uint32_t cn, const uint8_t* data, uint32_t n, uint8_t* out,
                 uint32_t cap) override;
  int rsaDecrypt(int flags, const uint8_t* priv, uint32_t pn, const uint8_t* data, uint32_t n, uint8_t* out,
                 uint32_t cap) override;
  int rsaSign(int algo, const uint8_t* priv, uint32_t pn, const uint8_t* digest, uint32_t dn, uint8_t* out,
              uint32_t cap) override;
  int pkcs12Parse(const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) override;
  // ---- board ----
  int backlightSet(int brightness, int warm) override;
  int backlightGet() override;
  int battery() override;
  // ---- async: queued on the render task, run on the loop task ----
  int wifiConnectStart() override;
  int keygenStart(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) override;
  int netStart(const char* request, uint32_t len, const uint8_t* body, uint32_t bn, uint8_t* resp,
               uint32_t cap) override;
  int fetchStart(const char* request, uint32_t len, const char* dest) override;
  int textInputStart(const char* prompt, char* out, uint32_t cap) override;
  int poll() override;
  // ---- button hints and back button ----
  int buttonHintsHeight() override;
  void drawButtonHints(freeink::ui::DrawTarget& target, const freeink::ui::Rect& band,
                       const char* const labels[4]) override;
  int backButton(const freeink::ui::Rect& rect) override;

  // ---- loop-task side, driven by DessenAppActivity ----
  bool wantsKeyboard() const { return pending_ == Op::TextInput && !done_; }
  // Runs queued work on the loop task. True when render can resume the VM.
  bool serviceAsyncWork();
  const std::string& keyboardPrompt() const { return text_; }
  void deliverText(const char* text);
  void cancelText();
  // The app joined Wi-Fi itself, so its screen turns the radio off when it leaves.
  bool startedWifi() const { return startedWifi_; }
  // Home stopped a download: true once, so the activity leaves as Home does.
  bool takeHome();
  // Back stopped a download: true once, so the activity hands the app that
  // Back when it next waits, and the app does what Back does.
  bool takeBack();
  bool backPending() const { return backPending_; }
  bool isBackTap(int x, int y) const;

 private:
  enum class Op : uint8_t { None, Net, Fetch, Keygen, TextInput, WifiStart, WifiConnecting };

  int start(Op op);
  bool cancelled();
  int runNet();
  int runFetch();
  int runKeygen();

  const std::string appName_, appDir_;
  GfxRenderer& renderer_;
  MappedInputManager& input_;
  int16_t back_[4] = {};  // back_button's rect: x, y, width, height (panel pixels)
  std::unique_ptr<freeink::content::Crypto> crypto_;
  struct Shelf;
  std::unique_ptr<Shelf> shelf_;
  DessenReadingStats readingStats_;

  // Single outstanding async op. Buffers point into guest memory (valid while
  // the VM is parked). Request strings from the syscall stack are copied.
  Op pending_ = Op::None;
  bool done_ = false;
  bool home_ = false;
  bool backPending_ = false;
  bool stopped_ = false;  // the running transfer was stopped by Back or Home
  bool startedWifi_ = false;
  int result_ = 0;
  std::string text_;  // net/fetch request, or the keyboard prompt
  std::string dest_;
  const uint8_t* body_ = nullptr;
  uint32_t bodySize_ = 0;
  uint8_t* out_ = nullptr;  // net resp / keygen pub / text buffer
  uint32_t outCap_ = 0;
  uint8_t* priv_ = nullptr;  // keygen private buffer
  uint32_t privCap_ = 0;
  uint32_t bits_ = 0;
};

#endif  // CROSSPOINT_DESSEN_APPS
