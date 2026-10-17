#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "app.h"
#include "control.h"
#include <new>
#include "wifi_scan.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <strings.h>

namespace {
struct Probe {
  char prefix[256]{};
  size_t used = 0;
  bool utf8 = false;
  bool html = false;
  bool json = false;
  int status = -1;
  bool challenge = false;
};
esp_err_t event(esp_http_client_event_t *e) {
  auto &p = *static_cast<Probe *>(e->user_data);
  if (e->event_id == HTTP_EVENT_ON_HEADER &&
      !strcasecmp(e->header_key, "Content-Type")) {
    p.html = !strcmp(e->header_value, "text/html; charset=utf-8");
    p.json = !strcmp(e->header_value, "application/json; charset=utf-8");
    p.utf8 = p.json || p.html || !strcmp(e->header_value, "text/plain; charset=utf-8");
  }
  if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "WWW-Authenticate"))
    p.challenge = !strcmp(e->header_value, "Basic realm=\"ChengGe LAN Control\", charset=\"UTF-8\"");
  if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
    size_t n = std::min(static_cast<size_t>(e->data_len), sizeof(p.prefix) - 1 - p.used);
    memcpy(p.prefix + p.used, e->data, n);
    p.used += n;
  }
  return ESP_OK;
}
Probe request(const char *path, bool wrong_host = false, bool post = false,
    const char *ip = "192.168.4.1", const char *authorization = nullptr,
    bool wrong_origin = false, const char *token = nullptr) {
  Probe p;
  char url[96];
  snprintf(url, sizeof(url), "http://%s%s", ip, path);
  esp_http_client_config_t cfg{};
  cfg.url = url;
  cfg.timeout_ms = 2000;
  cfg.disable_auto_redirect = true;
  cfg.event_handler = event;
  cfg.user_data = &p;
  auto client = esp_http_client_init(&cfg);
  if (!client) return p;
  // Bounded local-only probes. Never save configuration or call remote APIs.
  esp_err_t err = esp_http_client_set_header(client, "Connection", "close");
  if (err == ESP_OK && wrong_host)
    err = esp_http_client_set_header(client, "Host", "invalid.local");
  if (err == ESP_OK && authorization)
    err = esp_http_client_set_header(client, "Authorization", authorization);
  if (err == ESP_OK && wrong_origin)
    err = esp_http_client_set_header(client, "Origin", "http://invalid.local");
  if (err == ESP_OK && post)
    err = esp_http_client_set_method(client, HTTP_METHOD_POST);
  if (err == ESP_OK && token) {
    err = esp_http_client_set_header(client, "X-Device-Token", token);
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Content-Type", "application/json");
    // Deliberately invalid: configuration parser must reject without any NVS writes.
    if (err == ESP_OK) err = esp_http_client_set_post_field(client, "{\"volume\":151}", 14);
  }
  if (err == ESP_OK) err = esp_http_client_perform(client);
  // With automatic Basic/Digest auth disabled, IDF returns NOT_SUPPORTED
  // after receiving a valid 401 challenge. Preserve that response for testing,
  // but never turn other client/network failures into a passing probe.
  const int status = esp_http_client_get_status_code(client);
  if (err == ESP_OK || (err == ESP_ERR_NOT_SUPPORTED && status == 401 && p.challenge))
    p.status = status;
  esp_http_client_cleanup(client);
  return p;
}
struct Credentials { std::string authorization, token; };
void probe_task(void *arg) {
  auto credentials = static_cast<Credentials *>(arg);
  vTaskDelay(pdMS_TO_TICKS(1000));
  const auto root = request("/");
  const auto absent = request("/http-selftest-missing");
  const auto wrong_host = request("/", true);
  // Missing token must be rejected BEFORE the configuration body is read.
  const auto no_token = request("/api/config", false, true);
  // GET is read-only; POST without the mutation token cannot trigger a scan.
  for (unsigned i = 0; i < 10 && wifi_scan_snapshot().state == "scanning"; ++i)
    vTaskDelay(pdMS_TO_TICKS(1000));
  const auto scan = request("/api/wifi/scan");
  const auto scan_no_token = request("/api/wifi/scan", false, true);
  const auto scan_state = wifi_scan_snapshot();
  bool scan_passed = scan.status == 200 && scan.json &&
                     strstr(scan.prefix, "\"state\":\"ready\"") &&
                     strstr(scan.prefix, "\"networks\":[") &&
                     scan_state.state == "ready" && scan_no_token.status == 403;
  printf("CHENGGE_WIFI_HTTP_SELFTEST get=%d json=%d ready=%d missing_token=%d seen=%u choices=%u passed=%d\n",
         scan.status, scan.json, scan_state.state == "ready", scan_no_token.status,
         scan_state.seen, unsigned(scan_state.networks.size()), scan_passed);
  bool page = root.html && strstr(root.prefix, "<title>火象 ESP32 直播助手</title>");
  bool passed = root.status == 200 && root.utf8 && page &&
                absent.status == 404 && absent.utf8 &&
                wrong_host.status == 403 && wrong_host.utf8 &&
                no_token.status == 403 && no_token.utf8;
  printf("CHENGGE_HTTP_SELFTEST root=%d utf8=%d page=%d not_found=%d wrong_host=%d missing_token=%d passed=%d\n",
         root.status, root.utf8, page, absent.status, wrong_host.status, no_token.status, passed);
  std::string ip;
  for (unsigned i = 0; i < 60; ++i) {
    { Guard lock; if (runtime.wifi && live::control_lan_ip(runtime.station_ip)) ip = runtime.station_ip; }
    if (!ip.empty()) break;
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
  if (!ip.empty()) {
    const char *auth = credentials->authorization.c_str();
    const auto guest = request("/", false, false, ip.c_str());
    const auto guest_status = request("/api/status", false, false, ip.c_str());
    const auto logged_in = request("/", false, false, ip.c_str(), auth);
    const auto bad_auth = request("/", false, false, ip.c_str(), "Basic invalid");
    const auto bad_host = request("/", true, false, ip.c_str(), auth);
    const auto bad_origin = request("/", false, false, ip.c_str(), auth, true);
    const auto no_csrf = request("/api/config", false, true, ip.c_str(), auth);
    const auto invalid = request("/api/config", false, true, ip.c_str(), auth, false, credentials->token.c_str());
    bool lan_passed = guest.status == 401 && guest.challenge && guest.utf8 &&
        guest_status.status == 401 && bad_auth.status == 401 &&
        logged_in.status == 200 && logged_in.html && bad_host.status == 403 &&
        bad_origin.status == 403 && no_csrf.status == 403 && invalid.status == 400;
    printf("CHENGGE_LAN_HTTP_SELFTEST guest=%d status_guest=%d challenge=%d login=%d bad_auth=%d bad_host=%d bad_origin=%d missing_token=%d invalid_config=%d passed=%d\n",
        guest.status, guest_status.status, guest.challenge, logged_in.status, bad_auth.status,
        bad_host.status, bad_origin.status, no_csrf.status, invalid.status, lan_passed);
    // Wait for live collection, then repeat the previously RAM-heavy read path.
    for (unsigned i = 0; i < 60; ++i) {
      bool connected;
      { Guard lock; connected = runtime.connected; }
      if (connected) break;
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
    unsigned events_ok = 0;
    const unsigned before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    for (unsigned i = 0; i < 12; ++i) {
      auto events = request("/api/events", false, false, ip.c_str(), auth);
      if (events.status == 200 && events.json && events.prefix[0] == '[') ++events_ok;
      vTaskDelay(pdMS_TO_TICKS(500));
    }
    const unsigned after = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    printf("CHENGGE_EVENTS_HTTP_SELFTEST requests=12 ok=%u retained=%u internal_before=%u internal_after=%u passed=%d\n",
        events_ok, unsigned(record_counts().retained_rows), before, after, events_ok == 12);
  } else printf("CHENGGE_LAN_HTTP_SELFTEST no_lan_ip=1 passed=0\n");
  delete credentials;
  vTaskDelete(nullptr);
}
} // namespace

// One bounded, local-only diagnostic per boot. No private response bodies logged.
void start_dashboard_probe(const std::string &authorization, const std::string &token) {
  auto credentials = new (std::nothrow) Credentials{authorization, token};
  if (!credentials || xTaskCreate(probe_task, "http_probe", 8192, credentials, 1, nullptr) != pdPASS) {
    delete credentials;
    printf("CHENGGE_HTTP_SELFTEST task_failed=1 passed=0\n");
  }
}
