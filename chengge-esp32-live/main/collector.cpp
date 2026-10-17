#include "app.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_random.h"
#include "esp_transport_ws.h"
#include "esp_websocket_client.h"
#include "freertos/queue.h"
#include "room.h"
#include "signature.h"
#include <cstring>
#include <cstdio>
#include <cinttypes>
#include "esp_heap_caps.h"
#include "sdkconfig.h"
#include <ctime>
#include <stdexcept>
#include <vector>
static constexpr const char *UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                  "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
// SDK transport builds the HTTP Upgrade request here, not in w.buffer_size.
static_assert(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL <= 32, "Retained event allocations need PSRAM");
static_assert(CONFIG_WS_BUFFER_SIZE >= 4096, "Douyin Upgrade headers require at least 4096 bytes");
static QueueHandle_t packets;
extern SemaphoreHandle_t decoder_drained;
static esp_websocket_client_handle_t ws = nullptr;
static std::string active_room;
struct Resolver {
  live::RoomScanner scan;
  std::string cookie;
  size_t total = 0;
  bool oversized = false;
  explicit Resolver(std::string rid) : scan(std::move(rid)) {};
};
static esp_err_t http_event(esp_http_client_event_t *e) {
  auto r = static_cast<Resolver *>(e->user_data);
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    if (r->oversized || e->data_len < 0 || r->total + e->data_len > 2 * 1024 * 1024) {
      r->oversized = true;
      return ESP_FAIL;
    }
    r->total += e->data_len;
    r->scan.feed(static_cast<char *>(e->data), e->data_len);
  }
  if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "Set-Cookie")) {
    std::string v = e->header_value;
    if (v.compare(0, 6, "ttwid=") == 0) {
      v = v.substr(0, v.find(';'));
      if (v.size() <= 1024 && v.find_first_of("\r\n") == std::string::npos)
        r->cookie = v;
    }
  }
  return ESP_OK;
}
// Metadata only: never emit signed URLs, cookies, keys or viewer names/text.
static void diagnostics() {
  Runtime snapshot;
  { Guard lock; snapshot = runtime; }
  // Read the exact uint64 snapshot under the recorder mutex. The page JSON uses
  // decimal strings intentionally; treating them as cJSON numbers reports zero.
  auto counts = record_counts();
  printf("CHENGGE_LIVE state=%s connected=%d frames=%" PRIu64
         " chats=%" PRIu64 " enters=%" PRIu64 " gifts=%" PRIu64 " members=%" PRIu64
         " retained=%u evicted=%" PRIu64 " dedup_evicted=%" PRIu64 " parse_errors=%" PRIu64
         " queue_drops=%" PRIu64 " ack_errors=%" PRIu64 " acks_sent=%" PRIu64 " storage_errors=%" PRIu64
         " unsupported=%" PRIu64 " free_internal=%u largest_internal=%u free_psram=%u decoder_stack_free_min=%u\n",
         snapshot.state.c_str(), snapshot.connected, snapshot.frames,
         counts.danmaku, counts.enters, counts.gifts, counts.members,
         unsigned(counts.retained_rows), counts.evicted_rows, counts.dedup_evictions,
         snapshot.parse_errors, snapshot.queue_drops, snapshot.ack_errors,
         snapshot.acks_sent, snapshot.storage_errors, snapshot.unsupported,
         unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
         unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
         unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)),
         snapshot.decoder_stack_free_min);
}
static bool resolve(const std::string &rid, live::Room &room, std::string &cookie) {
  Resolver r(rid);
  std::string url = "https://live.douyin.com/" + rid;
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.user_agent = UA;
  cfg.event_handler = http_event;
  cfg.user_data = &r;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.timeout_ms = 20000;
  cfg.disable_auto_redirect = true;
  cfg.buffer_size = 8192;
  auto c = esp_http_client_init(&cfg);
  if (!c)
    return false;
  auto err = esp_http_client_perform(c);
  int status = esp_http_client_get_status_code(c);
  esp_http_client_cleanup(c);
  { Guard lock; runtime.resolve_http_status = status; runtime.resolve_bytes = r.total; }
  printf("CHENGGE_RESOLVE web_room=%s http=%d bytes=%u error=%d oversized=%d room_found=%d cookie_present=%d\n",
         rid.c_str(), status, unsigned(r.total), int(err), r.oversized,
         !r.scan.result().room_id.empty(), !r.cookie.empty());
  if (err != ESP_OK || status != 200 || r.oversized || r.scan.result().room_id.empty())
    return false;
  room = r.scan.result();
  if (room.visitor_id.empty())
    room.visitor_id =
        std::to_string(7300000000000000000ULL + (uint64_t(esp_random()) << 24) + esp_random());
  cookie = r.cookie;
  return true;
}
static std::vector<uint8_t> assembly;
static bool assembling = false;
static size_t frame_offset = 0;
static void ws_event(void *, esp_event_base_t, int32_t event, void *ptr) {
  auto d = static_cast<esp_websocket_event_data_t *>(ptr);
  if (event == WEBSOCKET_EVENT_CONNECTED) {
    assembly.clear();
    assembling = false;
    Guard lock;
    runtime.connected = true;
    runtime.state = "connected_unverified";
    runtime.reason = "直播连接已建立，正在接收事件。";
    printf("CHENGGE_WS connected=1 upgrade_buffer=%d\n", CONFIG_WS_BUFFER_SIZE);
    return;
  }
  if (event == WEBSOCKET_EVENT_DISCONNECTED || event == WEBSOCKET_EVENT_ERROR) {
    assembly.clear();
    assembling = false;
    Guard lock;
    runtime.connected = false;
    runtime.state = "disconnected";
    runtime.reason = "连接断开；15秒后重新解析房间和生成签名后重试，不沿用旧会话。";
    if (d) {
      const auto &e = d->error_handle;
      printf("CHENGGE_WS connected=0 event=%d error_type=%d http=%d tls_error=%d tls_stack=%d cert_flags=%d errno=%d close=%d\n",
             int(event), int(e.error_type), e.esp_ws_handshake_status_code,
             int(e.esp_tls_last_esp_err), e.esp_tls_stack_err,
             e.esp_tls_cert_verify_flags, e.esp_transport_sock_errno, d->close_status_code);
    }
    return;
  }
  if (event != WEBSOCKET_EVENT_DATA || !d)
    return;
  if (d->op_code != 2 && d->op_code != 0)
    return;
  if (d->payload_offset == 0) {
    frame_offset = 0;
    if (d->op_code == 2) {
      assembly.clear();
      assembling = true;
    }
  }
  if (!assembling)
    return;
  if (d->data_len < 0 || d->payload_offset < 0 || d->payload_len < 0 ||
      size_t(d->payload_offset) != frame_offset || assembly.size() + d->data_len > live::MAX_WIRE) {
    assembling = false;
    assembly.clear();
    Guard lock;
    ++runtime.oversize;
    return;
  }
  auto b = reinterpret_cast<const uint8_t *>(d->data_ptr);
  if (d->data_len)
    assembly.insert(assembly.end(), b, b + d->data_len);
  frame_offset += d->data_len;
  if (frame_offset == size_t(d->payload_len) && d->fin) {
    auto packet = new (std::nothrow) std::vector<uint8_t>;
    if (packet)
      packet->swap(assembly);
    assembling = false;
    if (!packet || xQueueSend(packets, &packet, 0) != pdTRUE) {
      delete packet;
      Guard lock;
      ++runtime.queue_drops;
    }
  }
}
static void decode_task(void *) {
  for (;;) {
    std::vector<uint8_t> *b = nullptr;
    if (xQueueReceive(packets, &b, portMAX_DELAY) != pdTRUE)
      continue;
    if (!b) {
      xSemaphoreGive(decoder_drained);
      continue;
    }
    try {
      auto p = live::decode_packet({b->data(), b->size()}, active_room);
      {
        Guard lock;
        ++runtime.frames;
        runtime.unsupported += p.unsupported;
      }
      if (p.need_ack) {
        auto ack = live::push_frame("ack", p.ack, p.log_id);
        if (!ws || esp_websocket_client_send_bin(ws, reinterpret_cast<char *>(ack.data()),
                                                 ack.size(), pdMS_TO_TICKS(3000)) != static_cast<int>(ack.size())) {
          Guard lock;
          ++runtime.ack_errors;
        } else {
          Guard lock;
          ++runtime.acks_sent;
        }
      }
      for (auto &e : p.events) {
        e.received_time = std::time(nullptr);
        submit_event(e);
      }
    } catch (const std::exception &) {
      Guard lock;
      ++runtime.parse_errors;
    }
    delete b;
    {
      Guard lock;
      // ESP-IDF reports the minimum remaining stack in bytes, not words.
      runtime.decoder_stack_free_min = unsigned(uxTaskGetStackHighWaterMark(nullptr));
    }
  }
}
static void collect_task(void *) {
  for (;;) {
    Settings cfg;
    bool wifi;
    {
      Guard lock;
      cfg = settings;
      wifi = runtime.wifi && runtime.storage_ready;
    }
    if (!wifi) {
      set_state("waiting_wifi", "请在设备热点页面配置 Wi-Fi。");
      vTaskDelay(pdMS_TO_TICKS(3000));
      continue;
    }
    if (cfg.room_url.empty()) {
      set_state("waiting_room", "请填写直播间地址并保存重启。");
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    if (std::time(nullptr) < 1760000000) {
      set_state("waiting_time", "等待网络校时；未就绪时不跳过 TLS 证书校验。");
      vTaskDelay(pdMS_TO_TICKS(5000));
      continue;
    }
    diagnostics();
    printf("CHENGGE_CONFIG room_set=%d key_set=%d auto_reply=%d upgrade_buffer=%d\n",
           !cfg.room_url.empty(), !cfg.deepseek_key.empty(), cfg.auto_reply, CONFIG_WS_BUFFER_SIZE);
    std::string rid;
    try {
      rid = live::parse_link(cfg.room_url);
    } catch (const std::exception &) {
      set_state("invalid_room", "直播地址格式无效。");
      vTaskDelay(pdMS_TO_TICKS(10000));
      continue;
    }
    set_state("resolving", "ESP32 正在直接请求抖音直播页，不读取浏览器 Cookie。");
    live::Room room;
    std::string cookie;
    if (!resolve(rid, room, cookie)) {
      set_state("resolve_failed", "房间解析失败、非 200 或平台挑战；不绕过验证码。30 秒后重试。");
      vTaskDelay(pdMS_TO_TICKS(30000));
      continue;
    }
    {
      Guard lock;
      runtime.room_id = room.room_id;
    }
    set_state("signing", "ESP32 原生生成实验签名；平台接受性与真实事件仍需验证。");
    std::string signature;
    if (!signer_available() || sign_on_device(room.room_id, room.visitor_id, signature) != ESP_OK ||
        signature.empty() || signature.size() > 1024) {
      start_signer_status();
      vTaskDelay(pdMS_TO_TICKS(30000));
      continue;
    }
    // This path is real TLS/WSS transport, but cannot be activated by supplying a
    // copied signed URL, cloud signer, browser cookies or injected fake events.
    active_room = room.room_id;
    std::string url = live::douyin_websocket_url(room.room_id, room.visitor_id, signature, UA), headers = "Origin: https://live.douyin.com\r\n";
    if (url.empty()) {
      set_state("sign_failed", "签名输入与WebSocket字段不一致；未发起握手。30秒后重试。");
      vTaskDelay(pdMS_TO_TICKS(30000));
      continue;
    }
    if (!cookie.empty())
      headers += "Cookie: " + cookie + "\r\n";
    esp_websocket_client_config_t w{};
    w.uri = url.c_str();
    w.user_agent = UA;
    w.headers = headers.c_str();
    w.crt_bundle_attach = esp_crt_bundle_attach;
    w.disable_auto_reconnect = true;
    w.buffer_size = 8192; // Data frames only; CONFIG_WS_BUFFER_SIZE sizes HTTP Upgrade.
    w.task_stack = 8192;
    w.network_timeout_ms = 15000;
    w.ping_interval_sec = 3600;
    set_state("connecting", "ESP32 正在直接 TLS/WebSocket 握手；不使用电脑或云签名。尚未确认真实消息。");
    ws = esp_websocket_client_init(&w);
    if (!ws) {
      set_state("transport_failed", "WebSocket 初始化失败。");
      vTaskDelay(pdMS_TO_TICKS(30000));
      continue;
    }
    esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, ws_event, nullptr);
    auto started = esp_websocket_client_start(ws);
    bool ever = false;
    int seconds = 0;
    while (started == ESP_OK) {
      bool connected = esp_websocket_client_is_connected(ws);
      if (connected) {
        ever = true;
        auto hb = live::push_frame("hb");
        esp_websocket_client_send_with_opcode(
            ws,
            static_cast<ws_transport_opcodes_t>(WS_TRANSPORT_OPCODES_PING |
                                                WS_TRANSPORT_OPCODES_FIN),
            hb.data(), hb.size(), pdMS_TO_TICKS(3000));
      }
      bool failed;
      { Guard lock; failed = runtime.state == "disconnected"; }
      if (failed || (ever && !connected) || (!ever && seconds >= 30))
        break;
      if (seconds % 10 == 0)
        diagnostics();
      vTaskDelay(pdMS_TO_TICKS(5000));
      seconds += 5;
    }
    esp_websocket_client_stop(ws);
    // Drain queued packets while the stopped handle is valid. Decoder ACK cannot
    // dereference a destroyed client; tasks are synchronized by queue sentinel.
    std::vector<uint8_t> *stop = nullptr;
    xQueueSend(packets, &stop, portMAX_DELAY);
    // decoder task returns a semaphore after all older packets; configured below.
    extern SemaphoreHandle_t decoder_drained;
    xSemaphoreTake(decoder_drained, portMAX_DELAY);
    esp_websocket_client_destroy(ws);
    ws = nullptr;
    {
      Guard lock;
      runtime.connected = false;
      if (runtime.state != "disconnected") {
        runtime.state = started == ESP_OK ? "connection_timeout" : "transport_failed";
        runtime.reason = "直播连接未建立；15秒后重新解析并连接。";
      }
    }
    diagnostics();
    vTaskDelay(pdMS_TO_TICKS(15000));
  }
}
SemaphoreHandle_t decoder_drained;
void start_collector() {
  packets = xQueueCreate(4, sizeof(std::vector<uint8_t> *));
  decoder_drained = xSemaphoreCreateBinary();
  if (!packets || !decoder_drained)
    abort();
  if (xTaskCreate(decode_task, "live_decode", 12288, nullptr, 4, nullptr) != pdPASS ||
      xTaskCreate(collect_task, "live_collect", 12288, nullptr, 3, nullptr) != pdPASS)
    set_state("task_failed", "采集任务创建失败，生产不可用。");
}
