#pragma once
#include <string>
namespace live {
inline constexpr const char *CONTROL_USER = "admin";
inline constexpr const char *CONTROL_PASSWORD = "123456";
// Canonical RFC1918 IPv4 only: never show an arbitrary URL or a stale/zero IP.
inline bool control_lan_ip(const std::string &ip) {
  unsigned octets[4]{};
  size_t pos = 0;
  for (unsigned i = 0; i < 4; ++i) {
    size_t start = pos;
    while (pos < ip.size() && ip[pos] >= '0' && ip[pos] <= '9') {
      if (pos - start >= 3) return false;
      octets[i] = octets[i] * 10 + unsigned(ip[pos++] - '0');
    }
    if (pos == start || octets[i] > 255 || (pos - start > 1 && ip[start] == '0')) return false;
    if (i < 3 && (pos >= ip.size() || ip[pos++] != '.')) return false;
  }
  return pos == ip.size() && ip != "192.168.4.1" &&
      (octets[0] == 10 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
       (octets[0] == 192 && octets[1] == 168));
}
}
