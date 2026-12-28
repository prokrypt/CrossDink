#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <string>
#include <vector>

// True when `path` is the app.bin of an installed plugin whose manifest.json
// fits this device ("requires"). requireHome: and says it is a Home launcher ("home": true).
bool isInstalledDessenApp(const std::string& path, bool requireHome = false);

struct HomeApp {
  std::string name;  // plugin folder
  std::string appPath;
};
// The installed apps that can be the Home screen.
std::vector<HomeApp> scanHomeApps();

#endif  // CROSSPOINT_DESSEN_APPS
