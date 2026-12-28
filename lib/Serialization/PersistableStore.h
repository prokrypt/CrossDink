#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Logging.h>

#include <atomic>
#include <mutex>
#include <string>

/**
 * @brief Non-template core of PersistableStore.
 *
 * All ArduinoJson parse/serialize machinery is instantiated once here (in
 * PersistableStore.cpp) instead of in every store's translation unit. GCC
 * emits the JSON serializer/parser templates as local .isra clones per TU
 * (~0.5KB each), so keeping serializeJson/deserializeJson out of the stores
 * is what makes the abstraction flash-neutral.
 */
class PersistableStoreBase {
 protected:
  PersistableStoreBase() = default;
  ~PersistableStoreBase() = default;

  // Serializes saveToFile/loadFromFile against each other across FreeRTOS
  // tasks, so the JSON snapshot cannot tear mid-serialize and two concurrent
  // saves cannot write their documents out of order. Concurrent saves are
  // reachable: the web server task saves settings while the main task can too.
  //
  // It is deliberately held across the SD write. That is safe only because the
  // read path does NOT take it — derived stores build their snapshots (e.g.
  // CrossPointSettings::statusBarSpec) unlocked. If you ever lock this mutex on
  // a read path, you put it on the render path and stall rendering behind SD
  // I/O, and you create a storeMutex/storageMutex ordering hazard. Don't.
  mutable std::mutex storeMutex;

  // fromJson() implementations call this (instead of saveToFile()) when the
  // on-disk JSON used a legacy shape that was upgraded in memory.
  // loadFromFile() performs the save after releasing storeMutex; calling
  // saveToFile() from inside fromJson() would deadlock on storeMutex.
  void requestResave() { resaveRequested = true; }

  bool resaveRequested = false;

  // Tracks whether this store has had a load attempted, including attempts
  // that fail because the file is missing or unreadable. This is a per-store
  // lifecycle marker, not synchronization: ensureLoaded() must not be used to
  // make arbitrary cross-task access to a store safe.
  mutable bool loadAttempted_ = false;

 public:
  // Public so non-store JSON files (e.g. per-book bookmarks) can reuse them
  // instead of instantiating serializeJson/deserializeJson in their own TU —
  // that per-TU duplication is exactly what this class exists to prevent.

  // Rewrites path.bak, then path, in place (no temp file or rename), so one copy always
  // parses; readDocFromFile() falls back to path.bak. Deleting the store means removing both.
  static bool writeDocToFileAtomically(const char* path, const JsonDocument& doc);
  // Serializes doc into out (kept here so stores do not each instantiate serializeJson).
  static void serializeDoc(const JsonDocument& doc, String& out);
  // Same, for an already serialized document; skips the write when path already holds it.
  // compare false skips that read-back when the caller knows the card holds something else.
  static bool writeStringToFileAtomically(const char* path, const String& json, bool compare = true);
  // Writes json with a checksum behind it to path.bak, then path, always.
  static bool writeBothCopies(const char* path, const char* json, size_t len);
  // Length of the JSON in a store file's text, without the checksum and padding behind it.
  static size_t jsonLength(const String& text);
  // Restores a missing path from path.bak (an interrupted temp-file replacement). Returns whether path exists.
  static bool recoverBackup(const char* path);

  // Reads path and parses it into doc. Returns false silently when the file
  // does not exist (expected on first boot); logs on read/parse failure.
  // path.bak is used when path is missing, does not parse, or mixes two saves.
  // A copy held for a later write (heldJson) wins over the file.
  static bool readDocFromFile(const char* path, JsonDocument& doc);

  // Set by the app's HeldWrites: copies the held, not yet written contents of
  // path into out and returns true, or returns false when nothing is held.
  static inline bool (*heldJson)(const char* path, String& out) = nullptr;
  // Set by the app's HeldWrites: told what the card's path holds when readDocFromFile
  // parses it (the JSON alone), or data nullptr when that is unknown.
  static inline void (*cardJson)(const char* path, const char* data, size_t len) = nullptr;
};

/**
 * @brief Base class for persistable singletons using CRTP.
 *
 * Derived classes must provide:
 * - A private default constructor
 * - friend class PersistableStore<Derived>;
 * - static const char* getFilePath();
 * - void toJson(JsonDocument& doc) const;
 * - bool fromJson(JsonVariantConst doc);
 *
 * Note for implementers: read string values as `const char*` (e.g.
 * `obj["name"] | ""`), never as `| std::string("")` — ArduinoJson's
 * std::string converter drags a per-TU copy of the whole JSON serializer
 * into flash via its serializeJson fallback.
 *
 * Concurrency: saveToFile/loadFromFile lock storeMutex, so toJson/fromJson
 * always run under it. fromJson must signal legacy-shape upgrades with
 * requestResave(), never by calling saveToFile() directly (deadlock).
 */
template <typename T>
class PersistableStore : public PersistableStoreBase {
 protected:
  PersistableStore() = default;
  ~PersistableStore() = default;

 public:
  // Delete copy constructor and assignment
  PersistableStore(const PersistableStore&) = delete;
  PersistableStore& operator=(const PersistableStore&) = delete;

  // Load the store once before a caller uses it. The load attempt is marked by
  // loadFromFile() before any file or JSON work begins, so fromJson() can call
  // guarded mutators without recursively reloading the store.
  void ensureLoaded() const {
    if (loadAttempted_) return;
    const_cast<T*>(static_cast<const T*>(this))->loadFromFile();
  }

  static T& getInstance() {
    // SETTINGS is read all the time; a function static can cost a guard call
    // each time, so only the first call gets that far.
    static std::atomic<T*> ready{nullptr};
    if (T* existing = ready.load(std::memory_order_acquire)) return *existing;
    static T instance;
    ready.store(&instance, std::memory_order_release);
    return instance;
  }

  bool saveToFile() const {
    std::lock_guard<std::mutex> lock(storeMutex);
    JsonDocument doc;
    static_cast<const T*>(this)->toJson(doc);
    return writeDocToFileAtomically(T::getFilePath(), doc);
  }

  bool loadFromFile() {
    loadAttempted_ = true;
    bool ok;
    bool doResave;
    {
      std::lock_guard<std::mutex> lock(storeMutex);
      resaveRequested = false;
      JsonDocument doc;
      if (!readDocFromFile(T::getFilePath(), doc)) {
        return false;
      }
      ok = static_cast<T*>(this)->fromJson(doc.as<JsonVariantConst>());
      // Read the flag under the lock that guards the fromJson() that set it.
      doResave = resaveRequested;
      resaveRequested = false;
    }
    // Deliberately outside the lock: saveToFile() takes storeMutex itself.
    if (ok && doResave && !saveToFile()) {
      LOG_ERR("PERSIST", "Failed to resave %s after format update", T::getFilePath());
    }
    return ok;
  }
};
