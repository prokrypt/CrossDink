#include "PersistableStore.h"

#include <HalStorage.h>
#include <InPlaceFileWrite.h>
#include <Logging.h>
#include <ObfuscationUtils.h>

#include <cstring>

namespace {
// Behind the JSON: a newline, then the 32 bits of its FNV-1a hash as tabs (1) and spaces (0).
// Every JSON reader, older builds included, skips it like the padding that may follow.
constexpr size_t SEAL_BYTES = 33;

uint32_t hashOf(const char* data, const size_t len) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < len; ++i) hash = (hash ^ static_cast<uint8_t>(data[i])) * 16777619u;
  return hash;
}

// The hash stored in a file's text; false for one written by an older build or by hand.
bool storedHash(const String& text, const size_t jsonLen, uint32_t& hash) {
  if (text.length() < jsonLen + SEAL_BYTES || text[jsonLen] != '\n') return false;
  hash = 0;
  for (size_t i = 0; i < 32; ++i) {
    if (text[jsonLen + 1 + i] == '\t') hash |= 1u << i;
  }
  return true;
}

// Whether `text`, which parses, mixes an old and a new save: a cut between two sectors can leave
// valid JSON. Its hash then belongs to neither its content nor the .bak copy, written first. A file
// edited by hand still carries its .bak's hash and is taken as it is.
bool isTornMix(const String& text, const std::string& backupPath) {
  uint32_t hash = 0;
  const size_t len = PersistableStoreBase::jsonLength(text);
  if (!storedHash(text, len, hash) || hash == hashOf(text.c_str(), len)) return false;
  if (!Storage.exists(backupPath.c_str())) return false;
  const String backup = Storage.readFile(backupPath.c_str());
  const size_t backupLen = PersistableStoreBase::jsonLength(backup);
  uint32_t backupHash = 0;
  return storedHash(backup, backupLen, backupHash) && backupHash != hash &&
         backupHash == hashOf(backup.c_str(), backupLen);
}
}  // namespace

size_t PersistableStoreBase::jsonLength(const String& text) {
  size_t len = text.length();
  while (len > 0 && strchr(" \t\r\n", text[len - 1])) --len;
  return len;
}

bool PersistableStoreBase::writeBothCopies(const char* path, const char* json, const size_t len) {
  std::string sealed;
  sealed.reserve(len + SEAL_BYTES);
  sealed.assign(json, len);
  sealed += '\n';
  const uint32_t hash = hashOf(json, len);
  for (size_t i = 0; i < 32; ++i) sealed += (hash >> i) & 1u ? '\t' : ' ';
  Storage.mkdir("/.crossdink");
  const auto* data = reinterpret_cast<const uint8_t*>(sealed.data());
  return writeFileInPlace("PERSIST", (std::string(path) + ".bak").c_str(), data, sealed.size(), true) &&
         writeFileInPlace("PERSIST", path, data, sealed.size(), true);
}

bool PersistableStoreBase::writeDocToFileAtomically(const char* path, const JsonDocument& doc) {
  String json;
  serializeJson(doc, json);
  return writeStringToFileAtomically(path, json);
}

void PersistableStoreBase::serializeDoc(const JsonDocument& doc, String& out) {
  out = String();
  serializeJson(doc, out);
}

bool PersistableStoreBase::writeStringToFileAtomically(const char* path, const String& json, const bool compare) {
  // Two copies rewritten in place, .bak first, so one always parses (readDocFromFile
  // falls back to .bak). No temp file, rename or remove: creating recent.json.tmp
  // took ~139 ms on the card. Padding spaces from a longer save are ignored.
  // Callers may save unchanged values; an identical file is not rewritten.
  if (compare && Storage.exists(path)) {
    const String onCard = Storage.readFile(path);
    const size_t onCardLen = jsonLength(onCard);
    if (onCardLen == json.length() && strncmp(onCard.c_str(), json.c_str(), onCardLen) == 0) return true;
  }
  if (!writeBothCopies(path, json.c_str(), json.length())) {
    LOG_ERR("PERSIST", "Failed to write %s", path);
    return false;
  }
  return true;
}

bool PersistableStoreBase::readDocFromFile(const char* path, JsonDocument& doc) {
  String heldCopy;
  if (heldJson && heldJson(path, heldCopy)) {
    const auto error = deserializeJson(doc, heldCopy);
    if (!error) return true;
    LOG_ERR("PERSIST", "JSON parse error in held %s: %s; reading the card", path, error.c_str());
    doc.clear();
  }
  if (cardJson) cardJson(path, nullptr, 0);  // reading the card below: forget what it held until path parses
  std::string recoveryPath;
  const char* readPath = path;
  if (!Storage.exists(path)) {
    recoveryPath = std::string(path) + ".bak";
    if (!Storage.exists(recoveryPath.c_str())) {
      return false;  // Expected on first boot — not an error.
    }
    if (Storage.rename(recoveryPath.c_str(), path)) {
      LOG_INF("PERSIST", "Recovered interrupted write for %s", path);
    } else {
      LOG_ERR("PERSIST", "Could not restore backup for %s; reading backup directly", path);
      readPath = recoveryPath.c_str();
    }
  }
  String json = Storage.readFile(readPath);
  if (json.isEmpty()) {
    LOG_ERR("PERSIST", "Failed to read %s (empty)", readPath);
  } else {
    const auto error = deserializeJson(doc, json);
    if (!error && (readPath != path || !isTornMix(json, std::string(path) + ".bak"))) {
      if (cardJson && readPath == path) cardJson(path, json.c_str(), jsonLength(json));
      return true;
    }
    LOG_ERR("PERSIST", "%s in %s", error ? error.c_str() : "Two saves mixed", readPath);
    doc.clear();
  }
  // A save torn mid-write leaves path unreadable; its .bak copy was written first.
  if (readPath != path) return false;
  recoveryPath = std::string(path) + ".bak";
  if (!Storage.exists(recoveryPath.c_str())) return false;
  json = Storage.readFile(recoveryPath.c_str());
  const auto error = deserializeJson(doc, json);
  if (error) {
    LOG_ERR("PERSIST", "JSON parse error in %s: %s", recoveryPath.c_str(), error.c_str());
    return false;
  }
  LOG_ERR("PERSIST", "%s unreadable; loaded %s", path, recoveryPath.c_str());
  return true;
}

bool PersistableStoreBase::recoverBackup(const char* path) {
  if (Storage.exists(path)) return true;
  const std::string backupPath = std::string(path) + ".bak";
  if (!Storage.exists(backupPath.c_str()) || !Storage.rename(backupPath.c_str(), path)) return false;
  LOG_INF("PERSIST", "Recovered interrupted write for %s", path);
  return true;
}
