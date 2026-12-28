#include <gtest/gtest.h>

#include "util/DessenPathPolicy.h"

using dessenpath::allowed;

namespace {
constexpr std::string_view APP = "/.crossdink/plugins/launcher";
}

TEST(DessenPathPolicy, AllowsOwnFolderAndVisibleFiles) {
  for (const char* path : {"/", "/Books", "/Books/read.epub", "/Books/a.b/c d.epub", "/pluginsnot/file",
                           "/.crossdink/plugins/launcher", "/.crossdink/plugins/launcher/app.bin",
                           "/.crossdink/plugins/launcher/data", "/.Crossdink/plugins/LAUNCHER/data"}) {
    EXPECT_TRUE(allowed(path, APP, false)) << path;
  }
  for (const char* path :
       {"/Books/download.epub", "/.crossdink/plugins/launcher/data", "/.crossdink/plugins/launcher/saves/app.bin"}) {
    EXPECT_TRUE(allowed(path, APP, true)) << path;
  }
}

TEST(DessenPathPolicy, RejectsProtectedAndAmbiguousFatPaths) {
  for (const char* path : {"",
                           "relative/file",
                           "/.crossdink/settings.json",
                           "/.crosspoint/wifi.json",
                           "/.crossink/wifi.json",
                           "/.Crossdink/xfer/previous",
                           "/.crossdink",
                           "/CROSSD~1/wifi.json",
                           "/.crossdink./settings.json",
                           "/Books/../.crossdink/settings.json",
                           "/.crossdink//settings.json",
                           "/ .crossdink/wifi.json",
                           "/Books/.. /wifi.json",
                           "/.crossdink/plugins/other/token.json",
                           "/.crossdink/plugins/launcher-other/data",
                           "/plugins/other/token.json",
                           "/.plugins/other/data",
                           "/debug/remote-token",
                           "/Debug/remote-token",
                           "/System Volume Information/data",
                           "/XTCache/book",
                           "/Books\\foo",
                           "/Books/./file",
                           "/Books/",
                           "/Books/file."}) {
    EXPECT_FALSE(allowed(path, APP, false)) << path;
    EXPECT_FALSE(allowed(path, APP, true)) << path;
  }
}

TEST(DessenPathPolicy, KeepsInstallationFilesReadOnly) {
  for (const char* path : {"/", "/.crossdink/plugins/launcher", "/.crossdink/plugins/launcher/manifest.json",
                           "/.crossdink/plugins/launcher/APP.bin", "/.crossdink/plugins/launcher/device.json",
                           "/.crossdink/plugins/launcher/plugin.js", "/.crossdink/plugins/launcher/.installing"}) {
    EXPECT_FALSE(allowed(path, APP, true)) << path;
  }
}
