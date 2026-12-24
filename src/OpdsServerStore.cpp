#include "OpdsServerStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include "CrossPointSettings.h"
#include "network/HttpRedirectPolicy.h"
#include "util/OpdsDownloadFolder.h"
#include "util/UrlUtils.h"

namespace {
constexpr char FILENAME_FORMAT_AUTHOR_TITLE[] = "author_title";
constexpr char FILENAME_FORMAT_TITLE_AUTHOR[] = "title_author";
constexpr size_t MAX_HEADER_BYTES = 160;  // isValidHttpHeader: name plus value
constexpr char FILENAME_FORMAT_SERVER[] = "server_filename";

// Beyond isValidHttpHeader: these would break resumed downloads or the transport.
bool allowedOpdsHeader(const std::string_view name, const std::string_view value) {
  if (name.empty()) return value.empty();
  constexpr const char* TRANSPORT_HEADERS[] = {"range", "if-range", "user-agent", "accept-encoding",
                                               "proxy-authorization"};
  return isValidHttpHeader(name, value) &&
         std::none_of(std::begin(TRANSPORT_HEADERS), std::end(TRANSPORT_HEADERS),
                      [name](const char* header) { return HttpRedirectPolicy::equalsIgnoreCase(name, header); });
}
}  // namespace

const char* opdsFilenameFormatToJson(const OpdsFilenameFormat format) {
  switch (format) {
    case OpdsFilenameFormat::TITLE_AUTHOR:
      return FILENAME_FORMAT_TITLE_AUTHOR;
    case OpdsFilenameFormat::AUTHOR_TITLE:
    default:
      return FILENAME_FORMAT_AUTHOR_TITLE;
  }
}

OpdsFilenameFormat opdsFilenameFormatFromJson(const char* value) {
  if (value && strcmp(value, FILENAME_FORMAT_TITLE_AUTHOR) == 0) {
    return OpdsFilenameFormat::TITLE_AUTHOR;
  }
  return OpdsFilenameFormat::AUTHOR_TITLE;
}

bool applyOpdsFilenameSettings(JsonVariantConst object, OpdsServer& server) {
  const auto useServerFilename = object["useServerFilename"];
  if (!useServerFilename.isUnbound() && !useServerFilename.is<bool>()) return false;
  if (const char* format = object["filenameFormat"]) {
    server.filenameFormat = opdsFilenameFormatFromJson(format);
    if (useServerFilename.isUnbound() && strcmp(format, FILENAME_FORMAT_SERVER) == 0) {
      server.useServerFilename = true;
    }
  }
  if (!useServerFilename.isUnbound()) server.useServerFilename = useServerFilename.as<bool>();
  return true;
}

bool applyOpdsDownloadFolder(JsonVariantConst object, std::string& folder) {
  const auto value = object["downloadFolder"];
  if (value.isUnbound()) return true;
  if (!value.is<const char*>()) return false;
  const auto input = value.as<JsonString>();
  return OpdsDownloadFolder::normalize(std::string_view(input.c_str(), input.size()), folder);
}

bool parseOpdsCustomHeader(const std::string_view line, HttpHeader& header) {
  HttpHeader parsed;
  if (!parseHttpHeaderLine(line, parsed) || !allowedOpdsHeader(parsed.name, parsed.value)) return false;
  header = std::move(parsed);
  return true;
}

bool opdsUrlKeepsOrigin(const std::string& before, const std::string& after) {
  if (before.empty() || before == after) return true;
  HttpRedirectPolicy::Url a, b;
  return HttpRedirectPolicy::parseUrl(UrlUtils::ensureProtocol(before), a) &&
         HttpRedirectPolicy::parseUrl(UrlUtils::ensureProtocol(after), b) && HttpRedirectPolicy::sameOrigin(a, b);
}

bool OpdsServer::setCustomHeader(const size_t slot, HttpHeader header) {
  if (slot >= customHeaders.size() || !allowedOpdsHeader(header.name, header.value)) return false;
  if (!header.name.empty() && HttpRedirectPolicy::equalsIgnoreCase(header.name, customHeaders[1 - slot].name))
    return false;
  customHeaders[slot] = std::move(header);
  return true;
}

std::vector<std::pair<std::string, std::string>> OpdsServer::activeCustomHeaders() const {
  std::vector<std::pair<std::string, std::string>> result;
  for (const auto& header : customHeaders) {
    if (!header.name.empty()) result.emplace_back(header.name, header.value);
  }
  return result;
}

void OpdsServerStore::toJson(JsonDocument& doc) const {
  JsonArray arr = doc["servers"].to<JsonArray>();
  for (const auto& server : servers) {
    JsonObject obj = arr.add<JsonObject>();
    obj["name"] = server.name;
    obj["url"] = server.url;
    obj["username"] = server.username;
    obj["password_obf"] = obfuscation::obfuscateToBase64(server.password);
    obj["filenameFormat"] = opdsFilenameFormatToJson(server.filenameFormat);
    if (server.useServerFilename) obj["useServerFilename"] = true;
    if (!server.downloadFolder.empty()) obj["downloadFolder"] = server.downloadFolder;
    if (server.customHeaders[0].name.empty() && server.customHeaders[1].name.empty()) continue;
    auto headers = obj["headers"].to<JsonArray>();
    for (const auto& header : server.customHeaders) {
      auto entry = headers.add<JsonObject>();
      entry["name"] = header.name;
      entry["value_obf"] = obfuscation::obfuscateToBase64(header.value);
    }
  }
}

bool OpdsServerStore::fromJson(JsonVariantConst doc) {
  // Tolerate a missing/invalid 'servers' key (treat as empty list); only a
  // JSON parse error is fatal. A null JsonArray iterates zero times.
  servers.clear();
  JsonArrayConst arr = doc["servers"].as<JsonArrayConst>();
  servers.reserve(std::min(arr.size(), MAX_SERVERS));
  bool needsResave = false;

  for (JsonObjectConst obj : arr) {
    if (servers.size() >= OpdsServerStore::MAX_SERVERS) break;
    OpdsServer server;
    server.name = obj["name"] | "";
    server.url = obj["url"] | "";
    server.username = obj["username"] | "";
    // A hand-edited bad toggle keeps the default (off); keep the server.
    if (!applyOpdsFilenameSettings(obj, server)) {
      LOG_ERR("OPS", "Ignoring invalid useServerFilename for OPDS server: %s", server.name.c_str());
      server.filenameFormat = opdsFilenameFormatFromJson(obj["filenameFormat"] | "");
    }
    // A hand-edited bad folder falls back to the shared default; keep the server.
    if (!applyOpdsDownloadFolder(obj, server.downloadFolder)) {
      LOG_ERR("OPS", "Ignoring invalid download folder for OPDS server: %s", server.name.c_str());
      server.downloadFolder.clear();
    }
    obfuscation::DecodeStatus status = obfuscation::DecodeStatus::INVALID;
    server.password = obfuscation::deobfuscateFromBase64(obj["password_obf"] | "", &status);
    if (status == obfuscation::DecodeStatus::LEGACY && !server.password.empty()) {
      needsResave = true;
    }
    if (status == obfuscation::DecodeStatus::INVALID || status == obfuscation::DecodeStatus::EMPTY ||
        server.password.empty()) {
      server.password = obj["password"] | "";
      if (!server.password.empty()) needsResave = true;
    }
    if (status == obfuscation::DecodeStatus::INVALID && server.password.empty()) {
      LOG_ERR("OPS", "Ignoring unreadable password for OPDS server: %s", server.name.c_str());
    }
    size_t slot = 0;
    for (JsonObjectConst entry : obj["headers"].as<JsonArrayConst>()) {
      if (slot == server.customHeaders.size()) break;
      const char* name = entry["name"] | "";
      obfuscation::DecodeStatus headerStatus = obfuscation::DecodeStatus::INVALID;
      std::string value = obfuscation::deobfuscateFromBase64(entry["value_obf"] | "", MAX_HEADER_BYTES, &headerStatus);
      if (headerStatus == obfuscation::DecodeStatus::INVALID || headerStatus == obfuscation::DecodeStatus::TOO_LONG ||
          !server.setCustomHeader(slot, HttpHeader{name, std::move(value)})) {
        LOG_ERR("OPS", "Ignoring unreadable custom header %zu for OPDS server: %s", slot + 1, server.name.c_str());
      }
      ++slot;
    }
    servers.push_back(std::move(server));
  }

  if (needsResave) {
    LOG_DBG("OPS", "Resaving JSON with obfuscated passwords");
    requestResave();
  }

  return true;
}

bool OpdsServerStore::loadFromFile() {
  servers.clear();
  loaded_ = true;
  const bool hasStoreFile = Storage.exists(getFilePath());
  if (PersistableStore<OpdsServerStore>::loadFromFile()) {
    return true;
  }
  if (hasStoreFile) {
    return false;
  }

  if (migrateFromSettings()) {
    LOG_DBG("OPS", "Migrated legacy OPDS settings");
    return true;
  }

  return false;
}

void OpdsServerStore::ensureLoaded() const {
  if (loaded_) return;
  const_cast<OpdsServerStore*>(this)->loadFromFile();
}

void OpdsServerStore::release() {
  if (loaded_) hasServersHint_ = servers.empty() ? 0 : 1;
  std::vector<OpdsServer>().swap(servers);
  loaded_ = false;
}

bool OpdsServerStore::migrateFromSettings() {
  if (strlen(SETTINGS.opdsServerUrl) == 0) {
    return false;
  }

  OpdsServer server;
  server.name = "OPDS Server";
  server.url = SETTINGS.opdsServerUrl;
  server.username = SETTINGS.opdsUsername;
  server.password = SETTINGS.opdsPassword;
  servers.push_back(std::move(server));

  if (saveToFile()) {
    // Clear legacy fields so migration won't run again on next boot.
    SETTINGS.opdsServerUrl[0] = '\0';
    SETTINGS.opdsUsername[0] = '\0';
    SETTINGS.opdsPassword[0] = '\0';
    SETTINGS.saveToFile();
    LOG_DBG("OPS", "Migrated single-server OPDS config to opds.json");
    return true;
  }

  // Save failed; roll back in-memory state so callers don't see a partial migration.
  servers.clear();
  return false;
}

bool OpdsServerStore::addServer(const OpdsServer& server) {
  ensureLoaded();
  if (servers.size() >= MAX_SERVERS) {
    LOG_DBG("OPS", "Cannot add more servers, limit of %zu reached", MAX_SERVERS);
    return false;
  }

  std::string folder;
  if (!OpdsDownloadFolder::normalize(server.downloadFolder, folder)) {
    LOG_ERR("OPS", "Invalid OPDS download folder");
    return false;
  }
  servers.push_back(server);
  servers.back().downloadFolder = std::move(folder);
  return saveToFile();
}

bool OpdsServerStore::updateServer(size_t index, const OpdsServer& server) {
  ensureLoaded();
  if (index >= servers.size()) {
    return false;
  }

  std::string folder;
  if (!OpdsDownloadFolder::normalize(server.downloadFolder, folder)) {
    LOG_ERR("OPS", "Invalid OPDS download folder");
    return false;
  }
  servers[index] = server;
  servers[index].downloadFolder = std::move(folder);
  return saveToFile();
}

bool OpdsServerStore::removeServer(size_t index) {
  ensureLoaded();
  if (index >= servers.size()) {
    return false;
  }

  servers.erase(servers.begin() + static_cast<ptrdiff_t>(index));
  return saveToFile();
}

const OpdsServer* OpdsServerStore::getServer(size_t index) const {
  ensureLoaded();
  if (index >= servers.size()) {
    return nullptr;
  }
  return &servers[index];
}
