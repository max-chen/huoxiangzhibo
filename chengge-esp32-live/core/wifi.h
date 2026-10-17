#pragma once
#include <string>
#include <vector>
namespace live {
struct WifiNetwork {
  std::string ssid, security;
  int rssi = -127;
  unsigned channel = 0;
  bool open = false, supported = false;
};
// SSIDs are untrusted bytes. The configuration format accepts UTF-8 without NUL.
std::vector<WifiNetwork> wifi_choices(const std::vector<WifiNetwork> &raw);
std::string wifi_password_for(const std::string &old_ssid, const std::string &old_password,
                              const std::string &ssid, const std::string &password, bool clear);
} // namespace live
