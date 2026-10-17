#include "app.h"
#include "provisioning.h"
#include "wifi_scan.h"
#include "buttons.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <cstring>
#include <stdexcept>
#include <vector>
Settings settings;
Runtime runtime;
SemaphoreHandle_t state_mutex;
void set_state(const char *s, const char *r) {
  Guard lock;
  runtime.state = s;
  runtime.reason = r;
}
static std::string read(nvs_handle_t h, const char *k) {
  size_t n = 0;
  if (nvs_get_str(h, k, nullptr, &n) != ESP_OK || n > 20000 || !n)
    return "";
  std::vector<char> b(n);
  if (nvs_get_str(h, k, b.data(), &n) != ESP_OK)
    return "";
  return b.data();
}
static SemaphoreHandle_t settings_write_mutex;
void load_settings() {
  settings_write_mutex = xSemaphoreCreateMutex();
  if (!settings_write_mutex) abort();
  nvs_handle_t h;
  if (nvs_open("chengge", NVS_READONLY, &h) != ESP_OK)
    return;
  uint32_t volume = 0;
  bool have_volume = nvs_get_u32(h, "volume", &volume) == ESP_OK && volume <= 70;
  if (have_volume) settings.volume = volume;
  size_t n = 0;
  auto err = nvs_get_blob(h, "config_v1", nullptr, &n);
  if (err == ESP_ERR_NVS_NOT_FOUND) {
    nvs_close(h);
    return;
  }
  if (err != ESP_OK || n > 20000 || n < 25) {
    nvs_close(h);
    Guard lock;
    ++runtime.config_errors;
    return;
  }
  std::vector<uint8_t> b(n);
  err = nvs_get_blob(h, "config_v1", b.data(), &n);
  nvs_close(h);
  try {
    if (err != ESP_OK)
      throw std::runtime_error("NVS read");
    settings = live::decode_config({b.data(), n});
    if (have_volume) settings.volume = volume;
    if (b[3] != '3' && settings.tts_key.empty()) settings.tts_provider = "minimax";
  } catch (const std::exception &) {
    Guard lock;
    ++runtime.config_errors;
    runtime.reason = "配置损坏；保留原NVS内容，未加载密钥。";
  }
}
struct WriteGuard {
  WriteGuard() { xSemaphoreTake(settings_write_mutex, portMAX_DELAY); }
  ~WriteGuard() { xSemaphoreGive(settings_write_mutex); }
};
bool save_settings(const Settings &candidate, uint64_t volume_revision) {
  WriteGuard writer;
  Settings s = candidate;
  { Guard lock;
    if (runtime.shutting_down) return false;
    if (volume_revision != UINT64_MAX && volume_revision != runtime.volume_revision) s.volume = settings.volume;
  }
  std::vector<uint8_t> blob;
  try {
    blob = live::encode_config(s);
  } catch (const std::exception &) {
    return false;
  }
  nvs_handle_t h;
  if (nvs_open("chengge", NVS_READWRITE, &h) != ESP_OK)
    return false;
  // All settings occupy one NVS value: never persist a partially updated set.
  auto result = nvs_set_blob(h, "config_v1", blob.data(), blob.size());
  if (result == ESP_OK) result = nvs_set_u32(h, "volume", s.volume);
  if (result == ESP_OK)
    result = nvs_commit(h);
  nvs_close(h);
  if (result == ESP_OK) {
    Guard lock;
    runtime.restart_required = runtime.restart_required || settings.ssid != s.ssid ||
      settings.wifi_password != s.wifi_password || settings.room_url != s.room_url;
    settings = s;
    ++runtime.volume_revision; runtime.volume_saved_revision = runtime.volume_revision;
    return true;
  }
  return false;
}
void adjust_volume(int delta) {
  WriteGuard writer; Guard lock;
  if (runtime.shutting_down) return;
  unsigned value = live::volume_step(settings.volume, delta);
  if (value != settings.volume) { settings.volume = value; ++runtime.volume_revision; }
}
bool persist_volume() {
  WriteGuard writer;
  unsigned volume; uint64_t revision;
  { Guard lock; volume = settings.volume; revision = runtime.volume_revision;
    if (revision == runtime.volume_saved_revision) return true; }
  nvs_handle_t h;
  if (nvs_open("chengge", NVS_READWRITE, &h) != ESP_OK) return false;
  auto result = nvs_set_u32(h, "volume", volume);
  if (result == ESP_OK) result = nvs_commit(h);
  nvs_close(h);
  if (result == ESP_OK) { Guard lock; runtime.volume_saved_revision = revision; return true; }
  { Guard lock; ++runtime.config_errors; }
  return false;
}
static void net_event(void *, esp_event_base_t base, int32_t event, void *data) {
  if (base == WIFI_EVENT && event == WIFI_EVENT_STA_DISCONNECTED) {
    {
      Guard lock;
      auto d = static_cast<wifi_event_sta_disconnected_t *>(data);
      runtime.wifi_reason = "连接失败，设备将重试（原因码 " + std::to_string(d ? d->reason : 0) +
                            "）；请检查密码、2.4GHz网络和路由器。";
      runtime.station_ip.clear();
      runtime.wifi = false;
      runtime.connected = false;
    }
    // The Wi-Fi worker owns retry timing, so failed connections cannot starve scans.
  }
  if (base == IP_EVENT && event == IP_EVENT_STA_LOST_IP) {
    Guard lock;
    runtime.station_ip.clear();
    runtime.wifi = false;
    runtime.connected = false;
    runtime.wifi_reason = "局域网地址已失效，等待重新获取；可通过设备热点配置";
  }
  if (base == IP_EVENT && event == IP_EVENT_STA_GOT_IP) {
    auto p = static_cast<ip_event_got_ip_t *>(data);
    char ip[20];
    snprintf(ip, sizeof(ip), IPSTR, IP2STR(&p->ip_info.ip));
    Guard lock;
    runtime.wifi = true;
    runtime.wifi_reason = "已取得局域网地址；不代表外网、抖音或AI服务已连通";
    runtime.station_ip = ip;
  }
}
void start_network() {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, net_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, net_event, nullptr));
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  // Migrate the former random hotspot password to the user-requested default.
  // Update only this NVS key; retain upstream Wi-Fi, service keys and records.
  nvs_handle_t h;
  ESP_ERROR_CHECK(nvs_open("chengge", NVS_READWRITE, &h));
  const std::string password = live::kProvisioningPassword;
  if (live::needs_provisioning_password_update(read(h, "ap_password"))) {
    ESP_ERROR_CHECK(nvs_set_str(h, "ap_password", password.c_str()));
    ESP_ERROR_CHECK(nvs_commit(h));
  }
  nvs_close(h);
  wifi_config_t ap{};
  snprintf(reinterpret_cast<char *>(ap.ap.ssid), sizeof(ap.ap.ssid), "ChengGe-%02X%02X", mac[4],
           mac[5]);
  memcpy(ap.ap.password, password.data(), password.size());
  ap.ap.ssid_len = strlen(reinterpret_cast<char *>(ap.ap.ssid));
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  ap.ap.max_connection = 2;
  ap.ap.channel = 1;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
  if (!settings.ssid.empty()) {
    wifi_config_t sta{};
    memcpy(sta.sta.ssid, settings.ssid.data(), settings.ssid.size());
    memcpy(sta.sta.password, settings.wifi_password.data(), settings.wifi_password.size());
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
  }
  {
    Guard lock;
    runtime.ap_ssid = reinterpret_cast<char *>(ap.ap.ssid);
    runtime.ap_password = password;
  }
  ESP_ERROR_CHECK(esp_wifi_start());
  start_wifi_worker(!settings.ssid.empty());
  printf("\n火象 ESP32 配网: Wi-Fi %s / 密码 %s\n配置页 http://192.168.4.1（热点入口；联网后屏幕显示局域网控制地址）\n",
         ap.ap.ssid, password.c_str());
  esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, const_cast<char *>("pool.ntp.org"));
  esp_sntp_init();
}
