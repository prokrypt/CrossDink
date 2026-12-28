#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <string>

// True when `path` is the app.bin of an installed plugin whose manifest.json
// fits this device ("requires").
bool isInstalledDessenApp(const std::string& path);

#endif  // CROSSPOINT_DESSEN_APPS
