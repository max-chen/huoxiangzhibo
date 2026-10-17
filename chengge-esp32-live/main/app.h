#pragma once
#include "cJSON.h"
#include "config.h"
#include "buttons.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "protocol.h"
#include "ledger.h"
#include <string>
using Settings = live::Config;
struct Runtime {
  std::string state = "starting", reason = "", room_id, station_ip;
  std::string wifi_reason = "请选择附近网络并填写密码";
  std::string ap_ssid, ap_password, control_code, display_state = "disabled"; // Local screen only, never dashboard JSON.
  int resolve_http_status = 0;
  size_t resolve_bytes = 0;
  unsigned decoder_stack_free_min = 0;
  bool restart_required = false;
  bool paused = false, shutting_down = false, display_quiescent = false;
  live::VolumeHud volume_hud; // Volatile physical-key feedback; never persisted or API-triggered.
  uint64_t control_epoch = 0, volume_revision = 0, volume_saved_revision = 0;
  bool audio_driver_ready = false, audio_busy = false, audio_cancel = false;
  std::string audio_state = "disabled", local_tts_state = "model_missing";
  bool local_tts_ready = false, local_tts_installing = false;
  uint64_t display_frames = 0;
  bool wifi = false, connected = false, production_ready = false, storage_ready = false;
  uint64_t frames = 0, parse_errors = 0, queue_drops = 0, oversize = 0, ack_errors = 0,
           storage_errors = 0, unsupported = 0, config_errors = 0, acks_sent = 0;
};
extern Settings settings;
extern Runtime runtime;
extern SemaphoreHandle_t state_mutex;
class Guard {
public:
  Guard() { xSemaphoreTake(state_mutex, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(state_mutex); }
};
void set_state(const char *state, const char *reason = "");
void load_settings();
bool save_settings(const Settings &candidate, uint64_t volume_revision = UINT64_MAX);
void adjust_volume(int delta);
bool persist_volume();
void set_paused(bool paused);
void toggle_paused();
void power_boot_guard();
void start_controls();
void drain_records();
void start_network();
void start_dashboard();
void start_collector();
bool start_records();
bool submit_event(const live::Event &event);
cJSON *events_json();
cJSON *counts_json();
live::RecordCounts record_counts();
bool export_records(void *request);
void queue_reply(const live::Event &event);
void start_assistant();
void record_reply(const std::string &event_id, const std::string &room, const std::string &text,
                  const std::string &status);
void start_signer_status();
bool signer_available();
// Implement only with a reviewed, commercially authorized native signer.
esp_err_t sign_on_device(const std::string &room, const std::string &visitor,
                         std::string &signature);

void start_audio();
void queue_audio(const std::string &id, const std::string &room, const std::string &text, uint64_t epoch = UINT64_MAX);
bool request_voice_test();
bool request_audio_test();
bool request_local_tts_test();
void stop_audio();
