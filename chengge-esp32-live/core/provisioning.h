#pragma once
#include <string>

namespace live {
// User-requested shared provisioning password. Not the upstream Wi-Fi password.
inline constexpr char kProvisioningPassword[] = "123456789";
static_assert(sizeof(kProvisioningPassword) - 1 >= 8 &&
              sizeof(kProvisioningPassword) - 1 <= 63, "WPA2 passphrase length");
inline bool needs_provisioning_password_update(const std::string &saved) {
  return saved != kProvisioningPassword;
}
} // namespace live
