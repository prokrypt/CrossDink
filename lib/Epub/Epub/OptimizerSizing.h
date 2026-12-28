#pragma once

#include <ArduinoJson.h>

#include <cstring>

namespace OptimizerSizing {
// True when the File Transfer optimizer recorded a body text size choice, on or off, or when the
// manifest cannot be read. Manifests from before the choice existed lack the field.
inline bool specified(const uint8_t* bytes, const size_t length) {
  JsonDocument filter;
  filter["format"] = true;
  filter["version"] = true;
  filter["features"]["normalizeBodyFontSize"] = true;
  JsonDocument doc;
  if (filter.overflowed() ||
      deserializeJson(doc, bytes, length, DeserializationOption::Filter(filter.as<JsonVariantConst>()))) {
    return true;
  }
  return !strcmp(doc["format"] | "", "crossink-optimizer") && doc["version"] == 1 &&
         doc["features"]["normalizeBodyFontSize"].is<bool>();
}
}  // namespace OptimizerSizing
