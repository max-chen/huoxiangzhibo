#include "wifi.h"
#include "protocol.h"
#include <algorithm>
#include <stdexcept>
namespace live {
std::vector<WifiNetwork> wifi_choices(const std::vector<WifiNetwork> &raw) {
  std::vector<WifiNetwork> out;
  for (const auto &n : raw) {
    if (n.ssid.empty() || n.ssid.size() > 32 || n.channel < 1 || n.channel > 14 ||
        !valid_utf8({reinterpret_cast<const uint8_t *>(n.ssid.data()), n.ssid.size()})) continue;
    auto same = std::find_if(out.begin(), out.end(), [&](const auto &x) { return x.ssid == n.ssid; });
    if (same == out.end()) out.push_back(n);
    else if ((n.supported && !same->supported) ||
             (n.supported == same->supported && n.rssi > same->rssi)) *same = n;
  }
  std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
    return a.rssi != b.rssi ? a.rssi > b.rssi : a.ssid < b.ssid;
  });
  if (out.size() > 32) out.resize(32);
  return out;
}
std::string wifi_password_for(const std::string &old_ssid, const std::string &old_password,
                              const std::string &ssid, const std::string &password, bool clear) {
  if (!password.empty()) return password;
  if (clear || ssid.empty()) return "";
  if (ssid != old_ssid) throw std::runtime_error("更换 Wi-Fi 后请填写新密码；开放网络请勾选清除密码");
  return old_password;
}
} // namespace live
