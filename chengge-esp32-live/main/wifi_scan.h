#pragma once
#include "wifi.h"
#include "esp_err.h"
#include <cstdint>
struct WifiScanSnapshot {
  std::string state = "idle", error;
  std::vector<live::WifiNetwork> networks;
  unsigned seen = 0;
  uint32_t generation = 0;
  bool truncated = false;
};
void start_wifi_worker(bool configured);
esp_err_t request_wifi_scan();
WifiScanSnapshot wifi_scan_snapshot();
