#include "app.h"
#include "wifi_scan.h"
#include "esp_wifi.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>
namespace {
WifiScanSnapshot snapshot;
SemaphoreHandle_t wake;
bool configured = false;
uint32_t last_request = 0;
const char *security(wifi_auth_mode_t mode) {
  switch (mode) {
    case WIFI_AUTH_OPEN: return "开放";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    default: return "不支持的认证方式";
  }
}
bool supported(wifi_auth_mode_t mode) {
  return mode == WIFI_AUTH_OPEN || mode == WIFI_AUTH_WPA_PSK || mode == WIFI_AUTH_WPA2_PSK ||
         mode == WIFI_AUTH_WPA_WPA2_PSK || mode == WIFI_AUTH_WPA3_PSK || mode == WIFI_AUTH_WPA2_WPA3_PSK;
}
void scan() {
  bool online;
  { Guard lock; online = runtime.wifi; }
  // Never tear down a working STA connection. Stop only an unsuccessful connection
  // attempt so the driver's scan is not starved by repeated esp_wifi_connect().
  if (!online && configured) {
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(150));
  }
  wifi_scan_config_t cfg{};
  cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
  cfg.scan_time.active.max = 120;
  cfg.show_hidden = false;
  auto err = esp_wifi_scan_start(&cfg, true); // Runs in worker, not HTTP server.
  uint16_t total = 0, count = 32;
  wifi_ap_record_t records[32]{};
  if (err == ESP_OK) err = esp_wifi_scan_get_ap_num(&total);
  if (err == ESP_OK) err = esp_wifi_scan_get_ap_records(&count, records);
  esp_wifi_clear_ap_list(); // Free driver results even on error.
  std::vector<live::WifiNetwork> raw;
  if (err == ESP_OK) for (unsigned i = 0; i < count; ++i) {
    auto &r = records[i];
    raw.push_back({std::string(reinterpret_cast<char *>(r.ssid), strnlen(reinterpret_cast<char *>(r.ssid), 32)),
                   security(r.authmode), r.rssi, r.primary, r.authmode == WIFI_AUTH_OPEN, supported(r.authmode)});
  }
  auto choices = live::wifi_choices(raw);
  { Guard lock;
    snapshot.state = err == ESP_OK ? "ready" : "error";
    snapshot.error = err == ESP_OK ? "" : esp_err_to_name(err);
    snapshot.networks = std::move(choices);
    snapshot.seen = total;
    snapshot.truncated = total > 32;
    ++snapshot.generation;
    // No SSID/BSSID/private scan results in public logs.
    printf("CHENGGE_WIFI_SCAN state=%s seen=%u choices=%u truncated=%d generation=%lu error=%s\n",
           snapshot.state.c_str(), total, unsigned(snapshot.networks.size()), snapshot.truncated,
           (unsigned long)snapshot.generation, snapshot.error.c_str());
  }
}
void worker(void *) {
  TickType_t retry_at = xTaskGetTickCount();
  for (;;) {
    if (xSemaphoreTake(wake, pdMS_TO_TICKS(1000)) == pdTRUE) {
      scan();
      retry_at = xTaskGetTickCount();
    }
    bool online;
    { Guard lock; online = runtime.wifi; }
    auto now = xTaskGetTickCount();
    if (configured && !online && static_cast<int32_t>(now - retry_at) >= 0) {
      // Bounded attempts instead of immediate reconnect in the disconnect handler.
      esp_wifi_disconnect();
      esp_wifi_connect();
      retry_at = now + pdMS_TO_TICKS(20000);
    }
  }
}
} // namespace
WifiScanSnapshot wifi_scan_snapshot() { Guard lock; return snapshot; }
esp_err_t request_wifi_scan() {
  Guard lock;
  if (!wake) return ESP_ERR_INVALID_STATE;
  if (snapshot.state == "scanning") return ESP_OK;
  auto now = xTaskGetTickCount();
  if (last_request && static_cast<uint32_t>(now - last_request) < pdMS_TO_TICKS(10000))
    return ESP_ERR_INVALID_STATE;
  last_request = now ? now : 1;
  snapshot.state = "scanning";
  snapshot.error.clear();
  xSemaphoreGive(wake);
  return ESP_OK;
}
void start_wifi_worker(bool has_config) {
  configured = has_config;
  wake = xSemaphoreCreateBinary();
  if (!wake || xTaskCreate(worker, "wifi_worker", 8192, nullptr, 3, nullptr) != pdPASS) {
    Guard lock; snapshot.state = "error"; snapshot.error = "Wi-Fi 扫描任务启动失败";
    if (wake) { vSemaphoreDelete(wake); wake = nullptr; }
    return;
  }
  // The board scans on boot. Opening a phone page is never needed for collection.
  request_wifi_scan();
}
