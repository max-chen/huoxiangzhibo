#include <atomic>
#include "app.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_spiffs.h"
#include "freertos/queue.h"
#include "journal.h"
#include "ledger.h"
#include <cerrno>
#include <fcntl.h>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <unistd.h>
static live::Ledger ledger;
static SemaphoreHandle_t record_mutex;
static QueueHandle_t jobs;
static uint64_t sequence = 0;
static int active = 0;
static size_t journal_bytes = 0;
static bool writable = true;
static constexpr size_t JOURNAL_MAX = 512 * 1024;
static constexpr const char *paths[] = {"/records/events0.ndjson", "/records/events1.ndjson"};
static void num(cJSON *j, const char *k, uint64_t n) {
  auto s = std::to_string(n);
  cJSON_AddStringToObject(j, k, s.c_str());
}
static std::string str(cJSON *j, const char *k) {
  auto v = cJSON_GetObjectItemCaseSensitive(j, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}
static uint64_t number(cJSON *j, const char *k) {
  auto s = str(j, k);
  if (s.empty() || s.size() > 20)
    return 0;
  uint64_t n = 0;
  for (char c : s) {
    if (c < '0' || c > '9' || n > (UINT64_MAX - (c - '0')) / 10)
      return 0;
    n = n * 10 + c - '0';
  }
  return n;
}
static bool boolean(cJSON *j, const char *k) {
  return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, k));
}
static cJSON *json(const live::Event &e) {
  auto j = cJSON_CreateObject();
  for (auto p : {std::make_pair("type", e.type),
                 {"event_id", e.event_id},
                 {"room_id", e.room_id},
                 {"user_id", e.user_id},
                 {"nickname", e.nickname},
                 {"content", e.content},
                 {"gift_id", e.gift_id},
                 {"gift_name", e.gift_name},
                 {"group_id", e.group_id},
                 {"recipient_id", e.recipient_id},
                 {"quantity_mode", e.quantity_mode},
                 {"reply", e.reply},
                 {"reply_status", e.reply_status}})
    cJSON_AddStringToObject(j, p.first, p.second.c_str());
  cJSON_AddStringToObject(j, "source", "esp32_native_webcast");
  num(j, "sequence", e.sequence);
  num(j, "received_time", e.received_time);
  num(j, "platform_time", e.platform_time);
  num(j, "quantity", e.quantity);
  num(j, "increment", e.increment);
  num(j, "unit_diamonds", e.unit_diamonds);
  cJSON_AddBoolToObject(j, "quantity_known", e.quantity_known);
  cJSON_AddBoolToObject(j, "increment_known", e.increment_known);
  cJSON_AddBoolToObject(j, "unit_known", e.unit_known);
  cJSON_AddBoolToObject(j, "repeat_end", e.repeat_end);
  cJSON_AddBoolToObject(j, "truncated", e.truncated);
  return j;
}
static live::Event parse(cJSON *j) {
  live::Event e;
  e.type = str(j, "type");
  e.event_id = str(j, "event_id");
  e.room_id = str(j, "room_id");
  e.user_id = str(j, "user_id");
  e.nickname = str(j, "nickname");
  e.content = str(j, "content");
  e.gift_id = str(j, "gift_id");
  e.gift_name = str(j, "gift_name");
  e.group_id = str(j, "group_id");
  e.recipient_id = str(j, "recipient_id");
  e.quantity_mode = str(j, "quantity_mode");
  e.reply = str(j, "reply");
  e.reply_status = str(j, "reply_status");
  e.sequence = number(j, "sequence");
  e.received_time = number(j, "received_time");
  e.platform_time = number(j, "platform_time");
  e.quantity = number(j, "quantity");
  e.increment = number(j, "increment");
  e.unit_diamonds = number(j, "unit_diamonds");
  e.quantity_known = boolean(j, "quantity_known");
  e.increment_known = boolean(j, "increment_known");
  e.unit_known = boolean(j, "unit_known");
  e.repeat_end = boolean(j, "repeat_end");
  e.truncated = boolean(j, "truncated");
  return e;
}
static void storage_error() {
  Guard lock;
  ++runtime.storage_errors;
}
static bool valid_record(cJSON *j) {
  if (!cJSON_IsObject(j) || number(j, "sequence") == 0)
    return false;
  auto t = str(j, "type");
  return t == "danmaku" || t == "enter" || t == "member" || t == "gift" || t == "reply_update";
}
static live::JournalScan inspect(int file, uint64_t &first) {
  first = UINT64_MAX;
  return live::scan_journal(paths[file], [&](const std::string &row) {
    auto j = cJSON_ParseWithOpts(row.c_str(), nullptr, true);
    bool ok = valid_record(j);
    if (ok && first == UINT64_MAX)
      first = number(j, "sequence");
    cJSON_Delete(j);
    return ok;
  }, [] { vTaskDelay(1); });
}
static bool replay(int file) {
  auto scan = live::scan_journal(paths[file], [](const std::string &row) {
    auto j = cJSON_ParseWithOpts(row.c_str(), nullptr, true);
    if (!valid_record(j)) {
      cJSON_Delete(j);
      return false;
    }
    auto e = parse(j);
    cJSON_Delete(j);
    sequence = std::max(sequence, e.sequence);
    if (e.type == "reply_update")
      ledger.update_reply(e.room_id, e.event_id, e.reply, e.reply_status);
    else
      ledger.accept(e);
    return true;
  }, [] { vTaskDelay(1); });
  return scan.valid;
}
static void disable_storage() {
  writable = false;
  storage_error();
  Guard lock;
  runtime.storage_ready = false;
  runtime.state = "storage_failed";
  runtime.reason = "记录写入失败；停止接受新事件，不自动抹除记录。";
}
static bool append(live::Event &e) {
  if (!writable)
    return false;
  e.sequence = ++sequence;
  auto j = json(e);
  char *row = cJSON_PrintUnformatted(j);
  cJSON_Delete(j);
  if (!row) {
    disable_storage();
    return false;
  }
  size_t n = strlen(row);
  if (journal_bytes + n + 1 > JOURNAL_MAX) {
    active = 1 - active;
    if (!live::reset_journal(paths[active])) {
      cJSON_free(row);
      disable_storage();
      return false;
    }
    journal_bytes = 0;
  }
  bool ok = live::append_journal_line(paths[active], row);
  if (ok) journal_bytes += n + 1;
  cJSON_free(row);
  if (!ok)
    disable_storage();
  return ok;
}
static std::atomic<unsigned> pending_records{0};
static void record_task(void *) {
  unsigned seen_types = 0;
  for (;;) {
    live::Event *e = nullptr;
    if (xQueueReceive(jobs, &e, portMAX_DELAY) != pdTRUE)
      continue;
    bool accepted = false;
    xSemaphoreTake(record_mutex, portMAX_DELAY);
    if (e->type == "reply_update") {
      accepted = append(*e);
      if (accepted) ledger.update_reply(e->room_id, e->event_id, e->reply, e->reply_status);
    } else {
      e->sequence = sequence + 1;
      accepted = ledger.accept(*e);
      if (accepted && !append(*e))
        accepted = false;
    }
    xSemaphoreGive(record_mutex);
    if (accepted) {
      display_recorded_event(*e);
      unsigned bit = e->type == "danmaku" ? 1 : e->type == "enter" ? 2 : e->type == "gift" ? 4 : 0;
      if (bit && !(seen_types & bit)) {
        seen_types |= bit;
        // First confirmed durable record of each type; no viewer identity/text.
        printf("CHENGGE_RECORD type=%s durable=1 nickname_present=%d user_id_present=%d content_present=%d gift_id_present=%d gift_name_present=%d quantity_known=%d\n",
               e->type.c_str(), !e->nickname.empty(), !e->user_id.empty(), !e->content.empty(),
               !e->gift_id.empty(), !e->gift_name.empty(), e->quantity_known);
      }
    }
    if (accepted && e->type == "danmaku")
      queue_reply(*e);
    delete e;
    --pending_records;
  }
}
bool submit_event(const live::Event &event) {
  auto e = new (std::nothrow) live::Event(event);
  Guard lock;
  if (!e || !runtime.storage_ready || !jobs || runtime.shutting_down) {
    delete e; if (!runtime.shutting_down) ++runtime.queue_drops; return false;
  }
  ++pending_records;
  if (xQueueSend(jobs, &e, 0) != pdTRUE) {
    --pending_records; delete e; ++runtime.queue_drops; return false;
  }
  return true;
}
void drain_records() {
  // Caller first sets shutting_down under Guard; no new producers can enter.
  while (pending_records.load()) vTaskDelay(pdMS_TO_TICKS(20));
  if (record_mutex) { xSemaphoreTake(record_mutex, portMAX_DELAY); xSemaphoreGive(record_mutex); }
}
void record_reply(const std::string &id, const std::string &room, const std::string &text,
                  const std::string &status) {
  live::Event e;
  e.type = "reply_update";
  e.event_id = id;
  e.room_id = room;
  e.reply = text;
  e.reply_status = status;
  e.received_time = std::time(nullptr);
  submit_event(e);
}
cJSON *events_json() {
  auto a = cJSON_CreateArray();
  if (!record_mutex)
    return a;
  xSemaphoreTake(record_mutex, portMAX_DELAY);
  for (auto &e : ledger.rows())
    cJSON_AddItemToArray(a, json(e));
  xSemaphoreGive(record_mutex);
  return a;
}
live::RecordCounts record_counts() {
  if (!record_mutex) return {};
  xSemaphoreTake(record_mutex, portMAX_DELAY);
  auto result = ledger.counts();
  xSemaphoreGive(record_mutex);
  return result;
}
cJSON *counts_json() {
  auto j = cJSON_CreateObject();
  if (!record_mutex)
    return j;
  xSemaphoreTake(record_mutex, portMAX_DELAY);
  num(j, "danmaku", ledger.danmaku);
  num(j, "enters", ledger.enters);
  num(j, "members", ledger.members);
  num(j, "gift_events", ledger.gifts);
  num(j, "unknown_gifts", ledger.unknown_gifts);
  num(j, "verified_gift_delta", ledger.verified_gift_delta);
  num(j, "duplicates", ledger.duplicates);
  num(j, "evicted_rows", ledger.evicted_rows);
  num(j, "combo_evictions", ledger.combo_evictions);
  num(j, "dedup_evictions", ledger.dedup_evictions);
  cJSON_AddBoolToObject(j, "completeness_proven", false);
  cJSON_AddNumberToObject(j, "visible_limit", 256);
  cJSON_AddNumberToObject(j, "journal_byte_limit", 2 * JOURNAL_MAX);
  cJSON_AddStringToObject(j, "scope", "本次启动与保留日志回放范围，不是累计营收或唯一进场人数。");
  xSemaphoreGive(record_mutex);
  return j;
}
bool export_records(void *request) {
  auto r = static_cast<httpd_req_t *>(request);
  if (!record_mutex)
    return false;
  httpd_resp_set_type(r, "application/x-ndjson; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=chengge-events.ndjson");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  // Snapshot bounded files in PSRAM under the recorder lock, then release it
  // BEFORE sending to the client. A slow/disconnected download must not hold
  // the recorder hostage for every network timeout. Disk-copy time can still
  // backpressure the bounded queue; queue_drops stays visible.
  const size_t cap = 2 * JOURNAL_MAX;
  auto snapshot = static_cast<char *>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!snapshot) {
    httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "export memory");
    return false;
  }
  size_t used = 0;
  bool ok = true;
  xSemaphoreTake(record_mutex, portMAX_DELAY);
  for (int i : {1 - active, active}) {
    int fd = open(paths[i], O_RDONLY);
    if (fd < 0) {
      if (errno != ENOENT) ok = false;
      continue;
    }
    while (used < cap) {
      ssize_t n = read(fd, snapshot + used, cap - used);
      if (n < 0 && errno == EINTR) continue;
      if (n < 0) { ok = false; break; }
      if (n == 0) break;
      used += static_cast<size_t>(n);
    }
    if (used == cap) {
      char extra;
      ssize_t n;
      do { n = read(fd, &extra, 1); } while (n < 0 && errno == EINTR);
      if (n != 0) ok = false;
    }
    if (close(fd) != 0) ok = false;
    if (!ok)
      break;
  }
  xSemaphoreGive(record_mutex);
  if (!ok) {
    heap_caps_free(snapshot);
    httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "export read/size");
    return false;
  }
  for (size_t pos = 0; pos < used; pos += 2048) {
    if (httpd_resp_send_chunk(r, snapshot + pos, std::min(size_t(2048), used - pos)) != ESP_OK) {
      ok = false;
      break;
    }
  }
  heap_caps_free(snapshot);
  if (ok)
    ok = httpd_resp_send_chunk(r, nullptr, 0) == ESP_OK;
  return ok;
}
bool start_records() {
  esp_vfs_spiffs_conf_t conf{};
  conf.base_path = "/records";
  conf.partition_label = "records";
  conf.max_files = 5;
  conf.format_if_mount_failed = false;
  // Never silently format a corrupted filesystem and erase viewer records.
  auto err = esp_vfs_spiffs_register(&conf);
  if (err != ESP_OK) {
    set_state("storage_unavailable",
              "记录分区未格式化或损坏；请按说明首次烧录空白记录镜像。采集禁用。");
    return false;
  }
  record_mutex = xSemaphoreCreateMutex();
  jobs = xQueueCreate(32, sizeof(live::Event *));
  if (!record_mutex || !jobs)
    abort();
  uint64_t a, b;
  auto sa = inspect(0, a), sb = inspect(1, b);
  if (!sa.valid || !sb.valid) {
    storage_error();
    set_state("journal_corrupt", "完整记录行损坏；保留文件、停止采集，不自动格式化或删除。");
    return false;
  }
  for (int i : {0, 1}) {
    auto &scan = i ? sb : sa;
    if (scan.incomplete_tail) {
      storage_error();
      if (!live::truncate_incomplete_tail(paths[i], scan)) {
        set_state("journal_recovery_failed", "日志末行恢复失败；保留文件并停止采集。");
        return false;
      }
    }
  }
  int older = a <= b ? 0 : 1;
  if (!replay(older) || !replay(1 - older)) {
    set_state("journal_replay_failed", "记录回放失败，停止采集。");
    return false;
  }
  if (sa.lines && sb.lines)
    active = a <= b ? 1 : 0;
  else
    active = sb.lines ? 1 : 0;
  journal_bytes = active ? sb.valid_bytes : sa.valid_bytes;
  if (xTaskCreate(record_task, "live_records", 24576, nullptr, 2, nullptr) != pdPASS) {
    set_state("task_failed", "记录任务创建失败。");
    return false;
  }
  {
    Guard lock;
    runtime.storage_ready = true;
  }
  return true;
}
