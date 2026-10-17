#include "dashboard_access.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>


static sockaddr_storage address(const char *ip, int family) {
  sockaddr_storage out{};
  if (family == AF_INET) {
    sockaddr_in a{}; a.sin_family = AF_INET;
    assert(inet_pton(AF_INET, ip, &a.sin_addr) == 1);
    std::memcpy(&out, &a, sizeof(a));
  } else {
    sockaddr_in6 a{}; a.sin6_family = AF_INET6;
    assert(inet_pton(AF_INET6, ip, &a.sin6_addr) == 1);
    std::memcpy(&out, &a, sizeof(a));
  }
  return out;
}
int main() {
  auto ap4 = address("192.168.4.1", AF_INET);
  auto ap6 = address("::ffff:192.168.4.1", AF_INET6);
  assert(dashboard_ap_address(ap4, sizeof(sockaddr_in)));
  assert(dashboard_ap_address(ap6, sizeof(sockaddr_in6)));
  assert(dashboard_ap_address(ap4, sizeof(sockaddr_storage)));
  assert(dashboard_ap_address(ap6, sizeof(sockaddr_storage)));
  // Reproduce the former truncated-buffer interpretation of a mapped address.
  sockaddr_in old{}; std::memcpy(&old, &ap6, sizeof(old));
  assert(old.sin_addr.s_addr != inet_addr("192.168.4.1"));
  for (auto ip : {"192.168.1.1", "192.168.4.2", "127.0.0.1", "0.0.0.0", "10.0.0.1"})
    assert(!dashboard_ap_address(address(ip, AF_INET), sizeof(sockaddr_in)));
  for (auto ip : {"::ffff:192.168.1.1", "::ffff:192.168.4.2", "::ffff:127.0.0.1",
                 "::ffff:0.0.0.0", "::1", "::", "fe80::1", "::192.168.4.1"})
    assert(!dashboard_ap_address(address(ip, AF_INET6), sizeof(sockaddr_in6)));
  for (socklen_t n = 0; n < sizeof(sockaddr_in); ++n)
    assert(!dashboard_ap_address(ap4, n));
  for (socklen_t n = 0; n < sizeof(sockaddr_in6); ++n)
    assert(!dashboard_ap_address(ap6, n));
  assert(!dashboard_ap_address(ap6, sizeof(sockaddr_storage) + 1));
  sockaddr_storage unknown{}; unknown.ss_family = AF_UNIX;
  assert(!dashboard_ap_address(unknown, sizeof(unknown)));
  assert(dashboard_host_allowed("192.168.4.1"));
  assert(dashboard_host_allowed("192.168.4.1:80"));
  for (auto host : {"", "localhost", "192.168.1.1", "192.168.4.1:8003",
                    "192.168.4.1.evil", "192.168.4.1@evil", "192.168.4.1 "})
    assert(!dashboard_host_allowed(host));
  assert(!dashboard_host_allowed(nullptr));
  assert(dashboard_origin_allowed(nullptr));
  assert(dashboard_origin_allowed("http://192.168.4.1"));
  for (auto origin : {"", "null", "https://192.168.4.1", "http://localhost",
                      "http://192.168.4.1.evil", "http://192.168.1.1"})
    assert(!dashboard_origin_allowed(origin));
  assert(dashboard_token_allowed("test-token", "test-token"));
  assert(!dashboard_token_allowed(nullptr, "test-token"));
  assert(!dashboard_token_allowed("wrong", "test-token"));
  assert(!dashboard_token_allowed("", "test-token"));
  assert(!dashboard_token_allowed("", ""));
  assert(!dashboard_token_allowed("test-token", nullptr));
  const char *auth = "Basic test-auth";
  auto policy = [&](const char *ip, const char *current, const char *host,
                    const char *origin = nullptr, const char *credential = nullptr) {
    return dashboard_access(address(ip, AF_INET), sizeof(sockaddr_storage), current,
        host, origin, credential, auth);
  };
  assert(policy("192.168.4.1", "", "192.168.4.1") == DashboardAccess::allowed);
  for (auto ip : {"192.168.1.88", "10.0.0.9", "172.16.0.1", "172.31.255.250"}) {
    assert(policy(ip, ip, ip) == DashboardAccess::login_required);
    assert(policy(ip, ip, ip, nullptr, "wrong") == DashboardAccess::login_required);
    assert(policy(ip, ip, ip, nullptr, auth) == DashboardAccess::allowed);
    assert(policy(ip, ip, "invalid.local", nullptr, auth) == DashboardAccess::denied);
    assert(policy(ip, ip, ip, "http://evil.local", auth) == DashboardAccess::denied);
    assert(policy(ip, "", ip, nullptr, auth) == DashboardAccess::denied);
    assert(policy(ip, "192.168.1.99", ip, nullptr, auth) == DashboardAccess::denied);
  }
  auto mapped = address("::ffff:192.168.1.88", AF_INET6);
  assert(dashboard_access(mapped, sizeof(mapped), "192.168.1.88", "192.168.1.88:80",
      "http://192.168.1.88:80", auth, auth) == DashboardAccess::allowed);
  for (auto ip : {"8.8.8.8", "127.0.0.1", "0.0.0.0", "172.15.1.1", "172.32.0.1"})
    assert(policy(ip, ip, ip, nullptr, auth) == DashboardAccess::denied);
  assert(dashboard_access(address("fe80::1", AF_INET6), sizeof(mapped), "fe80::1",
      "fe80::1", nullptr, auth, auth) == DashboardAccess::denied);
  assert(!dashboard_auth_allowed(auth, ""));
  assert(!dashboard_auth_allowed(nullptr, auth));
  assert(!dashboard_auth_allowed(auth, nullptr));
  for (auto ip : {"192.168.1.1 ", "0192.168.1.1", "10.1.2", "10.1.2.3.4", "10.1.2.-1"})
    assert(!live::control_lan_ip(ip));
  std::puts("PASS: AP IPv4/mapped IPv6, truncation, authenticated LAN, stale/public IP denial, Host/Origin/token policy");
}
