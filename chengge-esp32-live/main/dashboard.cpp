#include "app.h"
#include "wifi_scan.h"
#include "control.h"
#include "voice.h"
#include "local_tts.h"
#include "psa/crypto.h"
#include <fcntl.h>
#include <unistd.h>
#include <memory>
#include "esp_timer.h"
#include <cmath>
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "dashboard_http.h"
#include "dashboard_access.h"
#include "esp_random.h"
#include "mbedtls/base64.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "room.h"
#include <cstring>
#include <ctime>
#include <stdexcept>
extern const uint8_t page_start[] asm("_binary_dashboard_html_start");
extern const uint8_t page_end[] asm("_binary_dashboard_html_end");
static std::string csrf, lan_authorization;
static DashboardAccess access(httpd_req_t *r) {
  sockaddr_storage local{};
  socklen_t n = sizeof(local);
  if (getsockname(httpd_req_to_sockfd(r), reinterpret_cast<sockaddr *>(&local), &n) != 0)
    return DashboardAccess::denied;
  char host[128]{}, origin[128]{}, authorization[128]{};
  if (httpd_req_get_hdr_value_str(r, "Host", host, sizeof(host)) != ESP_OK)
    return DashboardAccess::denied;
  const bool has_origin = httpd_req_get_hdr_value_len(r, "Origin") != 0;
  if (has_origin && httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof(origin)) != ESP_OK)
    return DashboardAccess::denied;
  if (httpd_req_get_hdr_value_len(r, "Authorization") &&
      httpd_req_get_hdr_value_str(r, "Authorization", authorization, sizeof(authorization)) != ESP_OK)
    return DashboardAccess::denied;
  std::string ip;
  { Guard lock; if (runtime.wifi) ip = runtime.station_ip; }
  return dashboard_access(local, n, ip.c_str(), host, has_origin ? origin : nullptr,
                          authorization, lan_authorization.c_str());
}
static bool allowed(httpd_req_t *r, bool mutate = false) {
  if (access(r) != DashboardAccess::allowed) return false;
  if (mutate) {
    char token[80]{};
    if (httpd_req_get_hdr_value_str(r, "X-Device-Token", token, sizeof(token)) != ESP_OK ||
        !dashboard_token_allowed(token, csrf.c_str())) return false;
  }
  return true;
}
static esp_err_t denied(httpd_req_t *r) {
  if (access(r) == DashboardAccess::login_required) {
    httpd_resp_set_hdr(r, "WWW-Authenticate", "Basic realm=\"ChengGe LAN Control\", charset=\"UTF-8\"");
    return utf8_error(r, "401 Unauthorized", "请登录：用户名 admin，密码 123456。仅在可信局域网使用，不要设置公网端口转发。");
  }
  return utf8_error(r, "403 Forbidden", "访问被拒绝。请使用盒子屏幕上的控制地址；局域网访问需登录，修改操作需要页面令牌。也可连接设备热点后打开 http://192.168.4.1。");
}
static esp_err_t send_json(httpd_req_t *r, cJSON *j) {
  secure_headers(r);
  httpd_resp_set_type(r, "application/json; charset=utf-8");
  char *s = cJSON_PrintUnformatted(j);
  cJSON_Delete(j);
  if (!s)
    return utf8_error(r, "500 Internal Server Error", "memory");
  auto err = httpd_resp_sendstr(r, s);
  cJSON_free(s);
  return err;
}
static esp_err_t page(httpd_req_t *r) {
  if (!allowed(r))
    return denied(r);
  return utf8_page(r, reinterpret_cast<const char *>(page_start), page_end - page_start);
}
static void num(cJSON *j, const char *key, uint64_t n) {
  cJSON_AddStringToObject(j, key, std::to_string(n).c_str());
}
static esp_err_t status(httpd_req_t *r) {
  if (!allowed(r))
    return denied(r);
  auto j = cJSON_CreateObject();
  {
    Guard lock;
    for (auto p : {std::make_pair("state", runtime.state),
                   {"reason", runtime.reason},
                   {"room_id", runtime.room_id},
                   {"station_ip", runtime.station_ip}})
      cJSON_AddStringToObject(j, p.first, p.second.c_str());
    cJSON_AddStringToObject(j, "display_state", runtime.display_state.c_str());
    num(j, "display_frames", runtime.display_frames);
    cJSON_AddBoolToObject(j, "restart_required", runtime.restart_required);
    cJSON_AddStringToObject(j, "wifi_reason", runtime.wifi_reason.c_str());
    cJSON_AddBoolToObject(j, "wifi", runtime.wifi);
    cJSON_AddBoolToObject(j, "connected", runtime.connected);
    cJSON_AddBoolToObject(j, "production_ready", false);
    num(j, "frames", runtime.frames);
    num(j, "parse_errors", runtime.parse_errors);
    num(j, "queue_drops", runtime.queue_drops);
    num(j, "oversize", runtime.oversize);
    num(j, "ack_errors", runtime.ack_errors);
    num(j, "storage_errors", runtime.storage_errors);
    num(j, "unsupported", runtime.unsupported);
    num(j, "config_errors", runtime.config_errors);
    cJSON_AddBoolToObject(j, "audio_driver_ready", runtime.audio_driver_ready);
    cJSON_AddBoolToObject(j, "audio_busy", runtime.audio_busy);
    cJSON_AddBoolToObject(j, "paused", runtime.paused);
    cJSON_AddBoolToObject(j, "shutting_down", runtime.shutting_down);
    cJSON_AddBoolToObject(j, "local_tts_ready", runtime.local_tts_ready);
    cJSON_AddStringToObject(j, "local_tts_state", runtime.local_tts_state.c_str());
    cJSON_AddStringToObject(j, "voice_backend", live::cloud_voice(settings) ? settings.tts_provider.c_str() : "esp_tts");
    cJSON_AddStringToObject(j, "audio_state", runtime.audio_state.c_str());
    cJSON_AddNumberToObject(j, "resolve_http_status", runtime.resolve_http_status);
    num(j, "resolve_bytes", runtime.resolve_bytes);
    cJSON_AddBoolToObject(j, "storage_ready", runtime.storage_ready);
    auto cfg = cJSON_AddObjectToObject(j, "config");
    cJSON_AddStringToObject(cfg, "ssid", settings.ssid.c_str());
    cJSON_AddStringToObject(cfg, "room_url", settings.room_url.c_str());
    cJSON_AddStringToObject(cfg, "products", settings.products.c_str());
    cJSON_AddBoolToObject(cfg, "has_deepseek_key", !settings.deepseek_key.empty());
    cJSON_AddBoolToObject(cfg, "auto_reply", settings.auto_reply);
    cJSON_AddBoolToObject(cfg, "tts_enabled", settings.tts_enabled);
    cJSON_AddBoolToObject(cfg, "has_tts_key", !settings.tts_key.empty());
    cJSON_AddStringToObject(cfg, "tts_provider", settings.tts_provider.c_str());
    cJSON_AddStringToObject(cfg, "minimax_voice", settings.minimax_voice.c_str());
    cJSON_AddStringToObject(cfg, "tts_region", settings.tts_region.c_str());
    cJSON_AddStringToObject(cfg, "tts_voice", settings.tts_voice.c_str());
    cJSON_AddNumberToObject(cfg, "volume", settings.volume);
    cJSON_AddNumberToObject(cfg, "speech_rate", settings.speech_rate);
  }
  cJSON_AddStringToObject(j, "csrf", csrf.c_str());
  cJSON_AddBoolToObject(j, "native_signer", signer_available());
  cJSON_AddStringToObject(j, "signature_profile", "native-experimental-frontier-v1");
  cJSON_AddBoolToObject(j, "signature_platform_acceptance_on_board_verified", false);
  cJSON_AddBoolToObject(j, "audio_ready", false); // Audibility and real TTS not hardware-verified.
  cJSON_AddBoolToObject(j, "tts_implemented", true);
  cJSON_AddBoolToObject(j, "completeness_proven", false);
  cJSON_AddBoolToObject(j, "esp32_hardware_verified", false);
  cJSON_AddBoolToObject(j, "real_gift_verified", false);
  cJSON_AddStringToObject(j, "target",
                          "ESP32-S3 / N16R8（16MB Flash、8MB 八线 PSRAM），实机未验证");
  num(j, "psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  num(j, "internal_free", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  cJSON_AddItemToObject(j, "counts", counts_json());
  return send_json(r, j);
}
static esp_err_t events(httpd_req_t *r) {
  if (!allowed(r))
    return denied(r);
  return send_json(r, events_json());
}
static std::string string(cJSON *j, const char *key) {
  auto v = cJSON_GetObjectItemCaseSensitive(j, key);
  if (!v)
    return "";
  if (!cJSON_IsString(v))
    throw std::runtime_error("字段必须为文本");
  return v->valuestring;
}
static bool boolean(cJSON *j, const char *key) {
  auto v = cJSON_GetObjectItemCaseSensitive(j, key);
  if (!v)
    return false;
  if (!cJSON_IsBool(v))
    throw std::runtime_error("开关字段必须为布尔值");
  return cJSON_IsTrue(v);
}
static esp_err_t configure(httpd_req_t *r) {
  if (!allowed(r, true))
    return denied(r);
  char type[80]{};
  httpd_req_get_hdr_value_str(r, "Content-Type", type, sizeof(type));
  if (strcmp(type, "application/json"))
    return utf8_error(r, "400 Bad Request", "application/json required");
  if (!r->content_len || r->content_len > 24576)
    return utf8_error(r, "400 Bad Request", "config size limit");
  std::string b(r->content_len, '\0');
  size_t pos = 0;
  while (pos < b.size()) {
    int n = httpd_req_recv(r, b.data() + pos, b.size() - pos);
    if (n <= 0)
      return ESP_FAIL;
    pos += n;
  }
  if (b.find('\0') != std::string::npos || b.find("\\u0000") != std::string::npos)
    return utf8_error(r, "400 Bad Request", "NUL rejected");
  auto j = cJSON_ParseWithOpts(b.c_str(), nullptr, true);
  if (!cJSON_IsObject(j)) {
    cJSON_Delete(j);
    return utf8_error(r, "400 Bad Request", "invalid JSON");
  }
  Settings cfg; uint64_t revision;
  {
    Guard lock;
    cfg = settings; revision = runtime.volume_revision;
  }
  try {
    auto ssid = string(j, "ssid");
    cfg.wifi_password = live::wifi_password_for(cfg.ssid, cfg.wifi_password, ssid,
        string(j, "wifi_password"), boolean(j, "clear_wifi_password"));
    cfg.ssid = ssid;
    cfg.room_url = string(j, "room_url");
    if (!cfg.room_url.empty())
      live::parse_link(cfg.room_url);
    auto key = string(j, "deepseek_key");
    if (!key.empty() || boolean(j, "clear_deepseek_key"))
      cfg.deepseek_key = key;
    cfg.products = string(j, "products");
    cfg.auto_reply = boolean(j, "auto_reply");
    if (cJSON_HasObjectItem(j, "tts_provider")) {
      auto provider = string(j, "tts_provider");
      if (provider != cfg.tts_provider) cfg.tts_key.clear(); // Never cross-send provider credentials.
      cfg.tts_provider = provider;
    }
    if (cJSON_HasObjectItem(j, "minimax_voice")) cfg.minimax_voice = string(j, "minimax_voice");
    auto tts_key = string(j, "tts_key");
    if (!tts_key.empty() || boolean(j, "clear_tts_key")) cfg.tts_key = tts_key;
    for (auto pair : {std::make_pair("tts_region", &cfg.tts_region), {"tts_voice", &cfg.tts_voice}})
      if (cJSON_HasObjectItem(j, pair.first)) *pair.second = string(j, pair.first);
    if (cJSON_HasObjectItem(j, "tts_enabled")) cfg.tts_enabled = boolean(j, "tts_enabled");
    for (auto pair : {std::make_pair("volume", &cfg.volume), {"speech_rate", &cfg.speech_rate}}) {
      auto value = cJSON_GetObjectItemCaseSensitive(j, pair.first);
      if (!value) continue;
      if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) ||
          value->valuedouble < 0 || value->valuedouble > 150 || std::floor(value->valuedouble) != value->valuedouble)
        throw std::runtime_error("语速和音量必须为允许范围内的整数");
      *pair.second = static_cast<unsigned>(value->valuedouble);
    }
    live::validate_config(cfg);
    if (!save_settings(cfg, revision))
      throw std::runtime_error("配置保存失败，未启用新配置");
    stop_audio(); // Changing/disabling settings cancels existing speech, never resubmits paid work.
  } catch (const std::exception &e) {
    cJSON_Delete(j);
    return utf8_error(r, "400 Bad Request", e.what());
  }
  cJSON_Delete(j);
  auto out = cJSON_CreateObject();
  cJSON_AddBoolToObject(out, "saved", true);
  { Guard lock; cJSON_AddBoolToObject(out, "restart_required", runtime.restart_required); }
  return send_json(r, out);
}
static esp_err_t wifi_scan_result(httpd_req_t *r) {
  if (!allowed(r)) return denied(r);
  auto scan = wifi_scan_snapshot();
  auto j = cJSON_CreateObject();
  cJSON_AddStringToObject(j, "state", scan.state.c_str());
  cJSON_AddStringToObject(j, "error", scan.error.c_str());
  cJSON_AddNumberToObject(j, "generation", scan.generation);
  cJSON_AddNumberToObject(j, "seen", scan.seen);
  cJSON_AddBoolToObject(j, "truncated", scan.truncated);
  auto list = cJSON_AddArrayToObject(j, "networks");
  for (const auto &n : scan.networks) {
    auto row = cJSON_CreateObject();
    cJSON_AddStringToObject(row, "ssid", n.ssid.c_str());
    cJSON_AddStringToObject(row, "security", n.security.c_str());
    cJSON_AddNumberToObject(row, "rssi", n.rssi);
    cJSON_AddNumberToObject(row, "channel", n.channel);
    cJSON_AddBoolToObject(row, "open", n.open);
    cJSON_AddBoolToObject(row, "supported", n.supported);
    cJSON_AddItemToArray(list, row);
  }
  return send_json(r, j);
}
static esp_err_t wifi_scan_start(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  if (request_wifi_scan() != ESP_OK)
    return utf8_error(r, "429 Too Many Requests", "请间隔10秒再扫描，或等待扫描任务恢复");
  return wifi_scan_result(r);
}
static esp_err_t audio_test(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  if (!request_audio_test()) return utf8_error(r, "400 Bad Request", "扬声器不可用或正在忙");
  auto j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "queued", true);
  return send_json(r, j);
}
static esp_err_t voice_test(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  if (!request_voice_test()) return utf8_error(r, "409 Conflict", "请先继续运行；音频忙或驱动未就绪");
  auto j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "queued", true); return send_json(r, j);
}
static esp_err_t pause_control(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  toggle_paused();
  auto j = cJSON_CreateObject(); { Guard lock; cJSON_AddBoolToObject(j, "paused", runtime.paused); }
  return send_json(r, j);
}
static esp_err_t local_tts_test(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  if (!request_local_tts_test()) return utf8_error(r, "409 Conflict", "音频忙、语音包正在安装或驱动未就绪");
  auto j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "queued", true); return send_json(r, j);
}
static esp_err_t voice_model(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  if (r->content_len != LOCAL_VOICE_SIZE) return utf8_error(r, "400 Bad Request", "语音包大小不匹配，请选择随固件提供的 tts-voice.dat");
  bool busy;
  { Guard lock; busy = runtime.shutting_down || !runtime.storage_ready || runtime.audio_busy || runtime.local_tts_installing || runtime.local_tts_ready;
    if (!busy) { runtime.local_tts_installing = true; runtime.local_tts_state = "model_installing"; } }
  if (busy) return utf8_error(r, "409 Conflict", "语音包已就绪、存储不可用或音频任务正在运行");
  const char *temporary = "/records/tts-voice.tmp";
  int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  auto buffer = static_cast<uint8_t *>(heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  bool ok = fd >= 0 && buffer && psa_hash_setup(&hash, PSA_ALG_SHA_256) == PSA_SUCCESS;
  size_t received = 0; int64_t started = esp_timer_get_time();
  while (ok && received < LOCAL_VOICE_SIZE && esp_timer_get_time() - started < 300000000) {
    int n = httpd_req_recv(r, reinterpret_cast<char *>(buffer), std::min(size_t(8192), LOCAL_VOICE_SIZE - received));
    if (n <= 0) { ok = false; break; }
    ok = psa_hash_update(&hash, buffer, n) == PSA_SUCCESS;
    size_t written = 0;
    while (ok && written < size_t(n)) {
      auto got = write(fd, buffer + written, n - written);
      if (got <= 0) ok = false; else written += got;
    }
    received += n; vTaskDelay(1);
  }
  uint8_t digest[32]{}; size_t digest_len = 0;
  ok = ok && received == LOCAL_VOICE_SIZE && psa_hash_finish(&hash, digest, sizeof(digest), &digest_len) == PSA_SUCCESS && digest_len == 32 && local_voice_digest(digest);
  psa_hash_abort(&hash); heap_caps_free(buffer);
  if (fd >= 0) { if (ok && fsync(fd) != 0) ok = false; if (close(fd) != 0) ok = false; }
  if (ok) ok = rename(temporary, LOCAL_VOICE_PATH) == 0;
  if (!ok) unlink(temporary);
  { Guard lock; runtime.local_tts_installing = false; runtime.local_tts_state = ok ? "model_installed" : "model_install_failed"; }
  printf("CHENGGE_LOCAL_TTS install_ok=%d model_bytes=%u\n", ok ? 1 : 0, unsigned(received));
  if (!ok) return utf8_error(r, "400 Bad Request", "语音包上传或校验失败；未替换原语音包，请重试");
  auto j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "installed", true); return send_json(r, j);
}
static esp_err_t audio_stop(httpd_req_t *r) {
  if (!allowed(r, true)) return denied(r);
  stop_audio(); auto j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "cancel_requested", true);
  return send_json(r, j);
}
static void restart_task(void *) {
  vTaskDelay(pdMS_TO_TICKS(1000));
  esp_restart();
}
static esp_err_t restart(httpd_req_t *r) {
  if (!allowed(r, true))
    return denied(r);
  auto j = cJSON_CreateObject();
  cJSON_AddBoolToObject(j, "restarting", true);
  auto err = send_json(r, j);
  xTaskCreate(restart_task, "restart", 2048, nullptr, 1, nullptr);
  return err;
}
static esp_err_t download(httpd_req_t *r) {
  if (!allowed(r))
    return denied(r);
  secure_headers(r);
  return export_records(r) ? ESP_OK : ESP_FAIL;
}
static esp_err_t not_found(httpd_req_t *r, httpd_err_code_t) {
  if (!allowed(r)) return denied(r);
  return utf8_error(r, "404 Not Found", "页面不存在。请打开盒子屏幕底部的控制地址，或连接设备热点后访问 http://192.168.4.1。");
}
void start_dashboard_probe(const std::string &authorization, const std::string &token);
void start_dashboard() {
  // User-requested fixed LAN credentials. CSRF remains freshly randomized.
  std::string credentials = std::string(live::CONTROL_USER) + ":" + live::CONTROL_PASSWORD;
  unsigned char encoded[64]{}; size_t encoded_size = 0;
  ESP_ERROR_CHECK(mbedtls_base64_encode(encoded, sizeof(encoded), &encoded_size,
      reinterpret_cast<const unsigned char *>(credentials.data()), credentials.size()));
  lan_authorization = "Basic " + std::string(reinterpret_cast<char *>(encoded), encoded_size);
  { Guard lock; runtime.control_code = live::CONTROL_PASSWORD; }

  char token[65];
  for (int i = 0; i < 8; i++)
    snprintf(token + i * 8, 9, "%08lx", (unsigned long)esp_random());
  csrf = token;
  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 12288;
  cfg.max_uri_handlers = 14;
  cfg.max_open_sockets = 3;
  cfg.lru_purge_enable = true;
  cfg.recv_wait_timeout = 5;
  cfg.send_wait_timeout = 5;
  httpd_handle_t server;
  ESP_ERROR_CHECK(httpd_start(&server, &cfg));
  ESP_ERROR_CHECK(httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, not_found));
  for (auto route : {httpd_uri_t{"/", HTTP_GET, page, nullptr},
                     httpd_uri_t{"/api/status", HTTP_GET, status, nullptr},
                     httpd_uri_t{"/api/events", HTTP_GET, events, nullptr},
                     httpd_uri_t{"/api/config", HTTP_POST, configure, nullptr},
                     httpd_uri_t{"/api/restart", HTTP_POST, restart, nullptr},
                     httpd_uri_t{"/api/export", HTTP_GET, download, nullptr},
                     httpd_uri_t{"/api/audio/voice-test", HTTP_POST, voice_test, nullptr},
                     httpd_uri_t{"/api/control/pause", HTTP_POST, pause_control, nullptr},
                     httpd_uri_t{"/api/audio/test", HTTP_POST, audio_test, nullptr},
                     httpd_uri_t{"/api/audio/stop", HTTP_POST, audio_stop, nullptr},
                     httpd_uri_t{"/api/audio/local-test", HTTP_POST, local_tts_test, nullptr},
                     httpd_uri_t{"/api/audio/model", HTTP_POST, voice_model, nullptr},
                     httpd_uri_t{"/api/wifi/scan", HTTP_GET, wifi_scan_result, nullptr},
                     httpd_uri_t{"/api/wifi/scan", HTTP_POST, wifi_scan_start, nullptr}})
    ESP_ERROR_CHECK(httpd_register_uri_handler(server, &route));
  start_dashboard_probe(lan_authorization, csrf);
}

