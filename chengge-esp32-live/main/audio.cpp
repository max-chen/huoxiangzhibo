#include "app.h"
#include "audio.h"
#include "voice.h"
#include "minimax.h"
#include "minimax_json.h"
#include "screen.h"
#include "local_tts.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <memory>
#include <strings.h>

namespace {
i2s_chan_handle_t tx = nullptr;
QueueHandle_t jobs = nullptr;
struct AudioJob { std::string id, room, text; bool tone = false, local_test = false, preview = false; uint64_t epoch = UINT64_MAX; };
void state(const char *s) { Guard lock; runtime.audio_state = s; }
uint64_t active_epoch = UINT64_MAX;
bool cancelled() { Guard lock; return runtime.audio_cancel || !runtime.audio_driver_ready || runtime.paused || runtime.shutting_down || active_epoch != runtime.control_epoch; }
unsigned volume_now(unsigned cap = 70) { Guard lock; return std::min(settings.volume, cap); }
void update(const AudioJob &j, const char *s) {
  state(s);
  if (!j.tone && !j.local_test && !j.preview) record_reply(j.id, j.room, j.text, s);
}
struct Pcm {
  uint8_t *data = nullptr;
  size_t size = 0;
  bool bad = false, finished = false, media = false;
  int64_t started = esp_timer_get_time();
  ~Pcm() { heap_caps_free(data); }
};
esp_err_t receive(esp_http_client_event_t *e) {
  auto &p = *static_cast<Pcm *>(e->user_data);
  if (cancelled() || esp_timer_get_time() - p.started > 45000000) { p.bad = true; return ESP_FAIL; }
  if (e->event_id == HTTP_EVENT_ON_HEADER) {
    if (!strcasecmp(e->header_key, "Content-Type"))
      p.media = !strncasecmp(e->header_value, "audio/", 6) || !strncasecmp(e->header_value, "application/octet-stream", 24);
    if (!strcasecmp(e->header_key, "Content-Encoding") && strcasecmp(e->header_value, "identity")) p.bad = true;
  }
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    if (p.bad || e->data_len < 0 || p.size + e->data_len > live::AUDIO_MAX_BYTES) { p.bad = true; return ESP_FAIL; }
    std::memcpy(p.data + p.size, e->data, e->data_len); p.size += e->data_len;
  }
  if (e->event_id == HTTP_EVENT_ON_FINISH) p.finished = true;
  return p.bad ? ESP_FAIL : ESP_OK;
}
bool synthesize_azure(const Settings &cfg, const std::string &text, Pcm &pcm) {
  pcm.data = static_cast<uint8_t *>(heap_caps_malloc(live::AUDIO_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pcm.data) return false;
  std::string url, body;
  try { url = live::tts_url(cfg); body = live::tts_ssml(cfg, text); } catch (...) { return false; }
  esp_http_client_config_t hc{};
  hc.url = url.c_str(); hc.crt_bundle_attach = esp_crt_bundle_attach;
  hc.timeout_ms = 15000; hc.disable_auto_redirect = true;
  hc.buffer_size = 4096; hc.event_handler = receive; hc.user_data = &pcm;
  auto c = esp_http_client_init(&hc);
  if (!c) return false;
  esp_http_client_set_method(c, HTTP_METHOD_POST);
  esp_http_client_set_header(c, "Content-Type", "application/ssml+xml");
  esp_http_client_set_header(c, "Ocp-Apim-Subscription-Key", cfg.tts_key.c_str());
  esp_http_client_set_header(c, "X-Microsoft-OutputFormat", "raw-16khz-16bit-mono-pcm");
  esp_http_client_set_header(c, "User-Agent", "ChengGe-ESP32-Live");
  esp_http_client_set_post_field(c, body.data(), body.size());
  auto err = esp_http_client_perform(c);
  bool ok = err == ESP_OK && esp_http_client_get_status_code(c) == 200 &&
            esp_http_client_is_complete_data_received(c) && pcm.finished && pcm.media && !pcm.bad &&
            live::valid_pcm({pcm.data, pcm.size});
  esp_http_client_cleanup(c);
  return ok;
}
struct MiniPcm : Pcm {
  live::Sse stream;
  bool terminal = false;
  bool consume(const std::string &text) {
    return live::minimax_event(text, data, live::AUDIO_MAX_BYTES, size, terminal);
  }
};
esp_err_t receive_minimax(esp_http_client_event_t *e) {
  auto &p = *static_cast<MiniPcm *>(e->user_data);
  if (cancelled() || esp_timer_get_time() - p.started > 45000000) { p.bad = true; return ESP_FAIL; }
  if (e->event_id == HTTP_EVENT_ON_HEADER) {
    if (!strcasecmp(e->header_key, "Content-Type")) p.media = !strncasecmp(e->header_value, "text/event-stream", 17);
    if (!strcasecmp(e->header_key, "Content-Encoding") && strcasecmp(e->header_value, "identity")) p.bad = true;
  }
  if (e->event_id == HTTP_EVENT_ON_DATA) {
    if (e->data_len < 0 || !p.stream.feed({static_cast<const uint8_t *>(e->data), size_t(e->data_len)},
        [&p](const std::string &s) { return p.consume(s); })) p.bad = true;
  }
  if (e->event_id == HTTP_EVENT_ON_FINISH) p.finished = true;
  return p.bad ? ESP_FAIL : ESP_OK;
}
bool synthesize_minimax(const Settings &cfg, const std::string &text, MiniPcm &pcm) {
  if (text.empty() || text.size() > 1024) return false;
  pcm.data = static_cast<uint8_t *>(heap_caps_malloc(live::AUDIO_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pcm.data) return false;
  auto root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "model", "speech-2.8-turbo");
  cJSON_AddStringToObject(root, "text", text.c_str());
  cJSON_AddBoolToObject(root, "stream", true);
  auto options = cJSON_AddObjectToObject(root, "stream_options");
  cJSON_AddBoolToObject(options, "exclude_aggregated_audio", true);
  cJSON_AddStringToObject(root, "language_boost", "Chinese");
  auto voice = cJSON_AddObjectToObject(root, "voice_setting");
  cJSON_AddStringToObject(voice, "voice_id", cfg.minimax_voice.c_str());
  cJSON_AddNumberToObject(voice, "speed", cfg.speech_rate / 100.0);
  cJSON_AddNumberToObject(voice, "vol", 1); cJSON_AddNumberToObject(voice, "pitch", 0);
  auto audio = cJSON_AddObjectToObject(root, "audio_setting");
  cJSON_AddNumberToObject(audio, "sample_rate", 16000);
  cJSON_AddNumberToObject(audio, "channel", 1); cJSON_AddStringToObject(audio, "format", "pcm");
  char *body = cJSON_PrintUnformatted(root); cJSON_Delete(root);
  if (!body) return false;
  esp_http_client_config_t hc{};
  hc.url = "https://api.minimax.cn/v1/t2a_v2"; hc.crt_bundle_attach = esp_crt_bundle_attach;
  hc.timeout_ms = 15000; hc.disable_auto_redirect = true; hc.buffer_size = 4096;
  hc.event_handler = receive_minimax; hc.user_data = &pcm;
  auto c = esp_http_client_init(&hc);
  bool ok = false;
  if (c) {
    const std::string auth = "Bearer " + cfg.tts_key;
    esp_http_client_set_method(c, HTTP_METHOD_POST);
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "Authorization", auth.c_str());
    esp_http_client_set_header(c, "Accept", "text/event-stream");
    esp_http_client_set_post_field(c, body, strlen(body));
    auto err = esp_http_client_perform(c);
    ok = err == ESP_OK && esp_http_client_get_status_code(c) == 200 &&
      esp_http_client_is_complete_data_received(c) && pcm.finished && pcm.media && !pcm.bad &&
      pcm.terminal && pcm.stream.complete() && live::valid_pcm({pcm.data, pcm.size});
    esp_http_client_cleanup(c);
  }
  cJSON_free(body); return ok;
}
bool write_bytes(const void *data, size_t size) {
  const auto *p = static_cast<const uint8_t *>(data);
  while (size) {
    if (cancelled()) return false;
    size_t written = 0;
    if (i2s_channel_write(tx, p, size, &written, 1000) != ESP_OK || !written || written > size) return false;
    p += written; size -= written;
  }
  return true;
}
bool play(const uint8_t *pcm, size_t size, unsigned cap = 70) {
  if (cancelled() || i2s_channel_enable(tx) != ESP_OK) return false;
  bool ok = true;
  int16_t stereo[512]; // Internal stack; DMA driver copies it before returning.
  for (size_t offset = 0; ok && offset < size;) {
    size_t frames = std::min(size_t(256), (size - offset) / 2);
    unsigned volume = volume_now(cap);
    for (size_t i = 0; i < frames; ++i) {
      uint16_t value = pcm[offset] | uint16_t(pcm[offset + 1]) << 8; offset += 2;
      auto sample = live::scale_pcm(static_cast<int16_t>(value), volume);
      stereo[i*2] = sample; stereo[i*2+1] = sample;
    }
    ok = write_bytes(stereo, frames * 4);
  }
  // Flush real samples with >2 DMA rings of silence, then allow the last ring to drain.
  std::memset(stereo, 0, sizeof(stereo));
  for (int i = 0; ok && i < 8; ++i) ok = write_bytes(stereo, sizeof(stereo));
  if (ok) vTaskDelay(pdMS_TO_TICKS(60));
  auto stopped = i2s_channel_disable(tx);
  return ok && stopped == ESP_OK && !cancelled();
}
bool speak_local(const AudioJob &job, const Settings &cfg) {
  auto handle = local_tts_handle();
  if (!handle) { update(job, "local_tts_unavailable"); return false; }
  // The vendor engine supports Chinese; strip unsupported/control scalars.
  std::string text;
  for (auto c : live::screen_scalars(job.text, 512)) {
    if (c >= 0x4e00 && c <= 0x9fff) {
      text += char(0xe0 | (c >> 12)); text += char(0x80 | ((c >> 6) & 63)); text += char(0x80 | (c & 63));
    } else if (c == 0x3002 || c == 0xff01 || c == 0xff1f) text += '.';
    else if (c == 0xff0c || c == 0x3001 || c == 0xff1a || c == 0xff1b) text += ',';
    else if ((c >= '0' && c <= '9') || c == ' ' || c == ',' || c == '.' || c == '!' || c == '?' || c == ':') text += char(c);
    else text += ' ';
  }
  update(job, "audio_synthesizing");
  esp_tts_stream_reset(handle);
  if (text.empty() || !esp_tts_parse_chinese(handle, text.c_str())) { update(job, "tts_failed"); return false; }
  if (cancelled() || i2s_channel_enable(tx) != ESP_OK) { esp_tts_stream_reset(handle); update(job, "audio_failed"); return false; }
  update(job, "audio_playing");
  bool ok = true, complete = false; size_t frames = 0; int16_t stereo[512];
  const int64_t start = esp_timer_get_time();
  while (ok && !cancelled() && esp_timer_get_time() - start < 45000000) {
    int n = 0; short *pcm = esp_tts_stream_play(handle, &n, live::local_voice_speed(cfg.speech_rate));
    if (n == 0) { complete = frames > 0; break; }
    if (!pcm || n < 0 || n > 16000 || frames + size_t(n) > 480000) { ok = false; break; }
    for (int offset = 0; ok && offset < n;) {
      size_t count = std::min(size_t(256), size_t(n - offset));
      unsigned volume = volume_now();
      for (size_t i = 0; i < count; ++i) stereo[i*2] = stereo[i*2+1] = live::scale_pcm(pcm[offset++], volume);
      ok = write_bytes(stereo, count * 4);
    }
    frames += n; vTaskDelay(1);
  }
  memset(stereo, 0, sizeof(stereo));
  for (int i = 0; ok && i < 8; ++i) ok = write_bytes(stereo, sizeof(stereo));
  if (ok) vTaskDelay(pdMS_TO_TICKS(60));
  ok = i2s_channel_disable(tx) == ESP_OK && ok && complete && !cancelled();
  esp_tts_stream_reset(handle);
  update(job, ok ? (job.local_test ? "local_test_transport_done" : "audio_transport_done") :
         (cancelled() ? "audio_cancelled" : "audio_failed"));
  printf("CHENGGE_LOCAL_TTS synth_ok=%d pcm_frames=%u speed=%u transport_ok=%d audible_verified=0\n",
         complete ? 1 : 0, unsigned(frames), live::local_voice_speed(cfg.speech_rate), ok ? 1 : 0);
  return ok;
}
void worker(void *) {
  for (;;) {
    AudioJob *raw = nullptr;
    if (xQueueReceive(jobs, &raw, pdMS_TO_TICKS(10000)) != pdTRUE) {
      bool load;
      { Guard lock; load = !runtime.paused && !runtime.shutting_down && !live::cloud_voice(settings) && runtime.storage_ready && !runtime.local_tts_ready && !runtime.audio_busy && !runtime.local_tts_installing; if (load) runtime.audio_busy = true; }
      if (load) { local_tts_handle(); Guard lock; runtime.audio_busy = false; }
      continue;
    }
    std::unique_ptr<AudioJob> j(raw);
    Settings cfg; bool ready;
    { Guard lock; cfg = settings; ready = runtime.wifi && runtime.storage_ready; active_epoch = j->epoch; }
    if (cancelled()) update(*j, "audio_cancelled");
    else if (j->tone && !cfg.volume) state("audio_muted");
    else if (j->tone) {
      state("test_tone");
      // 350ms local tone, no network request, <=25% gain even if configured louder.
      uint8_t tone[11200];
      for (size_t i = 0; i < sizeof(tone)/2; ++i) {
        double envelope = std::min(1.0, std::min(double(i)/320, double(sizeof(tone)/2-1-i)/320));
        int16_t s = static_cast<int16_t>(8000 * envelope * std::sin(6.283185307179586 * 660 * i / 16000));
        tone[i*2] = uint16_t(s) & 255; tone[i*2+1] = uint16_t(s) >> 8;
      }
      bool ok = play(tone, sizeof(tone), 25);
      state(ok ? "test_transport_done" : (cancelled() ? "audio_cancelled" : "audio_failed"));
      printf("CHENGGE_AUDIO test_transport_ok=%d audible_verified=0\n", ok ? 1 : 0);
    } else if (!cfg.volume) update(*j, "audio_muted");
    else if (j->local_test || !live::cloud_voice(cfg)) speak_local(*j, cfg);
    else if (!ready || std::time(nullptr) < 1760000000) update(*j, "audio_not_ready");
    else {
      update(*j, "audio_synthesizing"); MiniPcm pcm;
      bool ok = cfg.tts_provider == "minimax" ? synthesize_minimax(cfg, j->text, pcm) : synthesize_azure(cfg, j->text, pcm);
      if (cancelled()) update(*j, "audio_cancelled");
      else if (!ok) update(*j, "tts_failed");
      else {
        bool still_enabled;
        { Guard lock; still_enabled = settings.tts_enabled && runtime.storage_ready; }
        if (!still_enabled) update(*j, "audio_cancelled");
        else {
          update(*j, "audio_playing");
          ok = play(pcm.data, pcm.size);
          update(*j, ok ? "audio_transport_done" : (cancelled() ? "audio_cancelled" : "audio_failed"));
        }
      }
    }
    { Guard lock; runtime.audio_busy = false; }
  }
}
bool enqueue(AudioJob *j) {
  if (!j) return false;
  bool accepted = false;
  {
    Guard lock;
    if (jobs && runtime.audio_driver_ready && !runtime.audio_busy && !runtime.local_tts_installing &&
        !runtime.paused && !runtime.shutting_down && (j->epoch == UINT64_MAX || j->epoch == runtime.control_epoch)) {
      j->epoch = runtime.control_epoch;
      runtime.audio_busy = true; runtime.audio_cancel = false;
      accepted = xQueueSend(jobs, &j, 0) == pdTRUE;
      if (!accepted) runtime.audio_busy = false;
    }
  }
  if (!accepted) delete j;
  return accepted;
}
} // namespace
void stop_audio() { Guard lock; runtime.audio_cancel = true; }
bool request_audio_test() {
  auto j = new (std::nothrow) AudioJob;
  if (j) j->tone = true;
  return enqueue(j);
}
bool request_local_tts_test() {
  auto j = new (std::nothrow) AudioJob;
  if (j) { j->local_test = true; j->text = "大家好，我是火象。欢迎来到直播间。"; }
  return enqueue(j);
}
bool request_voice_test() {
  auto j = new (std::nothrow) AudioJob;
  if (j) { j->preview = true; j->text = "大家好，我是火象。欢迎来到直播间。"; }
  return enqueue(j);
}
void queue_audio(const std::string &id, const std::string &room, const std::string &text, uint64_t epoch) {
  bool driver;
  { Guard lock; driver = runtime.audio_driver_ready; }
  auto j = new (std::nothrow) AudioJob{id, room, text};
  if (j) j->epoch = epoch;
  if (!enqueue(j)) record_reply(id, room, text, driver ? "audio_skipped_busy" : "audio_unavailable");
}
void start_audio() {
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.dma_desc_num = 6; chan.dma_frame_num = 128; chan.auto_clear_after_cb = true;
  auto err = i2s_new_channel(&chan, &tx, nullptr);
  if (err == ESP_OK) {
    i2s_std_config_t cfg{};
    cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000);
    // Duplicate mono to both stereo slots; independent of amplifier L/R selection.
    cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED; cfg.gpio_cfg.bclk = GPIO_NUM_15;
    cfg.gpio_cfg.ws = GPIO_NUM_16; cfg.gpio_cfg.dout = GPIO_NUM_7; cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    err = i2s_channel_init_std_mode(tx, &cfg);
  }
  if (err != ESP_OK) { if (tx) i2s_del_channel(tx); tx = nullptr; state("driver_failed"); return; }
  jobs = xQueueCreate(1, sizeof(AudioJob *));
  if (!jobs || xTaskCreate(worker, "live_audio", 24576, nullptr, 2, nullptr) != pdPASS) {
    if (jobs) vQueueDelete(jobs);
    jobs = nullptr;
    i2s_del_channel(tx); tx = nullptr; state("task_failed"); return;
  }
  { Guard lock; runtime.audio_driver_ready = true; runtime.audio_state = "idle"; }
  printf("CHENGGE_AUDIO driver_ready=1 sample_rate=16000 audible_verified=0\n");
#else
  state("unsupported_board");
#endif
}
