#if CROSSPOINT_DESSEN_APPS
#include "HomeApps.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <Memory.h>

#include "DessenPathPolicy.h"
#include "PluginLocations.h"

namespace {
constexpr size_t MAX_MANIFEST_SIZE = 8 * 1024;
constexpr std::string_view APP_FILE = "/app.bin";

bool regularAppFile(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForReadIfPresent("HOME", path, file)) return false;
  const bool regular = !file.isDirectory();
  file.close();
  return regular;
}

// The manifest is optional for requirements, but an unknown or malformed
// requirement must never let an incompatible app run.
bool meetsRequirements(JsonVariantConst value) {
  if (value.isUnbound()) return true;
  if (!value.is<JsonArrayConst>()) return false;
  const auto& pins = BoardConfig::ACTIVE.input;
  const bool hasButtons = pins.adcLadderPin >= 0 || pins.back >= 0 || pins.confirm >= 0 || pins.left >= 0 ||
                          pins.right >= 0 || pins.up >= 0 || pins.down >= 0;
  // cppcheck-suppress useStlAlgorithm ; ArduinoJson iterators do not fit it
  for (const JsonVariantConst requirement : value.as<JsonArrayConst>()) {
    const std::string_view name = requirement | "";
    if (!((name == "touch" && gpio.hasTouch()) || (name == "buttons" && hasButtons) ||
          (name == "psram" && psramHeapAvailable())))
      return false;
  }
  return true;
}
}  // namespace

bool isInstalledDessenApp(const std::string& path, const bool requireHome) {
  if (!dessenpath::canonical(path) || !path.ends_with(APP_FILE) || !regularAppFile(path)) return false;
  const std::string directory = path.substr(0, path.size() - APP_FILE.size());
  const std::string name = directory.substr(directory.rfind('/') + 1);
  if (PluginLocations::findPluginDir(name.c_str()) != directory) return false;
  std::string raw;
  if (!Storage.readFileToString("HOME", directory + "/manifest.json", MAX_MANIFEST_SIZE, raw)) return false;
  JsonDocument filter;
  filter["requires"] = true;
  filter["home"] = true;
  JsonDocument doc;
  return deserializeJson(doc, raw, DeserializationOption::Filter(filter)) == DeserializationError::Ok &&
         meetsRequirements(doc["requires"]) && (!requireHome || doc["home"] == true);
}

std::vector<HomeApp> scanHomeApps() {
  std::vector<HomeApp> apps;
  for (const PluginLocations::Entry& plugin : PluginLocations::scanPlugins()) {
    const std::string appPath = plugin.dir + "/app.bin";
    if (plugin.hasManifest && isInstalledDessenApp(appPath, true)) apps.push_back({plugin.name, appPath});
  }
  return apps;
}

#endif  // CROSSPOINT_DESSEN_APPS
