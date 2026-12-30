#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <string>
#include <vector>

// True when `path` is the app.bin of an installed plugin whose manifest.json
// fits this device ("requires"). requireHome: and says it is a Home launcher ("home": true).
// title: receives the manifest's "title", or the plugin folder's name when it has none.
bool isInstalledDessenApp(const std::string& path, bool requireHome = false, std::string* title = nullptr);

struct HomeApp {
  std::string title;  // the manifest's, as the Plugins screen shows it
  std::string appPath;
};
// The installed apps that can be the Home screen.
std::vector<HomeApp> scanHomeApps();

#endif  // CROSSPOINT_DESSEN_APPS
