#pragma once
#include "lwip/sockets.h"
#include "control.h"
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

// Validate the socket's LOCAL destination, including IPv4-mapped IPv6.
inline std::string dashboard_local_ip(const sockaddr_storage &address, socklen_t size) {
  if (size > sizeof(address)) return "";
  unsigned char ip[4]{};
  if (address.ss_family == AF_INET && size >= sizeof(sockaddr_in)) {
    sockaddr_in v4{}; std::memcpy(&v4, &address, sizeof(v4));
    std::memcpy(ip, &v4.sin_addr, 4);
  } else if (address.ss_family == AF_INET6 && size >= sizeof(sockaddr_in6)) {
    sockaddr_in6 v6{}; std::memcpy(&v6, &address, sizeof(v6));
    const unsigned char prefix[] = {0,0,0,0,0,0,0,0,0,0,0xff,0xff};
    if (std::memcmp(&v6.sin6_addr, prefix, sizeof(prefix))) return "";
    std::memcpy(ip, reinterpret_cast<const unsigned char *>(&v6.sin6_addr)+12, 4);
  } else return "";
  char out[16]; std::snprintf(out, sizeof(out), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  return out;
}
inline bool dashboard_ap_address(const sockaddr_storage &address, socklen_t size) {
  return dashboard_local_ip(address, size) == "192.168.4.1";
}
inline bool dashboard_host_allowed(const char *host, const char *ip = "192.168.4.1") {
  return host && ip && *ip && (std::string(host) == ip || std::string(host) == std::string(ip)+":80");
}
inline bool dashboard_origin_allowed(const char *origin, const char *ip = "192.168.4.1") {
  return !origin || (ip && *ip && (std::string(origin) == std::string("http://")+ip ||
      std::string(origin) == std::string("http://")+ip+":80"));
}
inline bool dashboard_auth_allowed(const char *authorization, const char *expected) {
  if (!authorization || !expected || !*expected || std::strlen(authorization) != std::strlen(expected)) return false;
  unsigned diff = 0;
  for (size_t i = 0; expected[i]; ++i) diff |= unsigned(authorization[i]) ^ unsigned(expected[i]);
  return diff == 0;
}
enum class DashboardAccess { denied, login_required, allowed };
inline DashboardAccess dashboard_access(const sockaddr_storage &local, socklen_t size,
    const char *station_ip, const char *host, const char *origin,
    const char *authorization, const char *expected) {
  const auto ip = dashboard_local_ip(local, size);
  const bool ap = ip == "192.168.4.1";
  const bool lan = station_ip && ip == station_ip && live::control_lan_ip(ip);
  if ((!ap && !lan) || !dashboard_host_allowed(host, ip.c_str()) ||
      !dashboard_origin_allowed(origin, ip.c_str())) return DashboardAccess::denied;
  if (!ap && !dashboard_auth_allowed(authorization, expected)) return DashboardAccess::login_required;
  return DashboardAccess::allowed;
}
inline bool dashboard_token_allowed(const char *token, const char *expected) {
  return token && expected && *expected && !std::strcmp(token, expected);
}
