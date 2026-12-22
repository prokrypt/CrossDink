#pragma once
#include <string>
enum class SyncServerSupport { UNKNOWN, UNSUPPORTED, SUPPORTED };
struct TestCredentials {
  std::string server = "https://sync.test", user = "reader";
  const std::string& getBaseUrl() const { return server; }
  const std::string& getUsername() const { return user; }
  const std::string& getMd5Password() const { return user; }
  const std::string& getCustomHeaders() const { return user; }
  SyncServerSupport support = SyncServerSupport::UNKNOWN;
  void setServerSupport(SyncServerSupport value) { support = value; }
  SyncServerSupport counterIds = SyncServerSupport::UNKNOWN;
  void setCounterIdSupport(SyncServerSupport value) { counterIds = value; }
  SyncServerSupport getCounterIdSupport() const { return counterIds; }
};
inline TestCredentials testCredentials;
#define KOREADER_STORE testCredentials
