#include "app.h"
#include "buttons.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"

void set_paused(bool paused) {
  Guard lock;
  if (runtime.shutting_down || runtime.paused == paused) return;
  runtime.paused = paused; ++runtime.control_epoch;
  runtime.audio_cancel = true;
}
void toggle_paused() {
  Guard lock;
  if (runtime.shutting_down) return;
  runtime.paused = !runtime.paused; ++runtime.control_epoch;
  runtime.audio_cancel = true;
}
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
namespace {
bool latch(bool off) {
  nvs_handle_t h;
  if (nvs_open("chengge", NVS_READWRITE, &h) != ESP_OK) return false;
  auto err = nvs_set_u8(h, "power_off", off ? 1 : 0);
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h); return err == ESP_OK;
}
void middle_input() {
  rtc_gpio_deinit(GPIO_NUM_0);
  gpio_config_t c{}; c.pin_bit_mask = 1ULL << 0;
  c.mode = GPIO_MODE_INPUT; c.pull_up_en = GPIO_PULLUP_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&c));
}
[[noreturn]] void sleep_off() {
  gpio_config_t bl{}; bl.pin_bit_mask = 1ULL << 13; bl.mode = GPIO_MODE_OUTPUT;
  ESP_ERROR_CHECK(gpio_config(&bl)); gpio_set_level(GPIO_NUM_13, 0);
  // Arm wake ONLY after release. A long press must not immediately wake itself.
  while (gpio_get_level(GPIO_NUM_0) == 0) vTaskDelay(pdMS_TO_TICKS(20));
  vTaskDelay(pdMS_TO_TICKS(80));
  ESP_ERROR_CHECK(esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL));
  ESP_ERROR_CHECK(esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0));
  ESP_ERROR_CHECK(rtc_gpio_pullup_en(GPIO_NUM_0));
  ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(GPIO_NUM_0));
  ESP_ERROR_CHECK(rtc_gpio_hold_dis(GPIO_NUM_21));
  ESP_ERROR_CHECK(rtc_gpio_init(GPIO_NUM_21));
  ESP_ERROR_CHECK(rtc_gpio_set_direction(GPIO_NUM_21, RTC_GPIO_MODE_OUTPUT_ONLY));
  ESP_ERROR_CHECK(rtc_gpio_set_level(GPIO_NUM_21, 0));
  ESP_ERROR_CHECK(rtc_gpio_hold_en(GPIO_NUM_21));
  // Battery: board power latch drops. USB: deep sleep, no timer/network wake.
  esp_deep_sleep_start();
  abort();
}
void shutdown() {
  if (!latch(true)) {
    Guard lock; runtime.reason = "关机状态保存失败，请重试";
    ++runtime.config_errors; return;
  }
  { Guard lock; runtime.shutting_down = true; runtime.paused = true;
    ++runtime.control_epoch; runtime.audio_cancel = true; }
  printf("CHENGGE_CONTROL shutdown_requested=1 auto_wake=0\n");
  // Never interrupt a SPIFFS model write/read or journal append with power removal.
  for (;;) {
    bool busy;
    { Guard lock; busy = runtime.audio_busy || runtime.local_tts_installing ||
        (!runtime.display_quiescent && runtime.display_state != "disabled"); }
    if (!busy) break;
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  persist_volume(); drain_records(); esp_wifi_stop();
  printf("CHENGGE_CONTROL shutdown_ready=1 wake_source=center_only\n");
  sleep_off();
}
void controls_task(void *) {
  live::Key left, middle, right;
  uint64_t last_change = 0, attempted = UINT64_MAX;
  for (;;) {
    uint64_t now = esp_timer_get_time() / 1000;
    auto m = middle.tick(gpio_get_level(GPIO_NUM_0) == 0, now, true);
    if (m == live::KeyAction::shutdown) shutdown();
    else if (m == live::KeyAction::click) toggle_paused();
    auto l = left.tick(gpio_get_level(GPIO_NUM_39) == 0, now, false);
    auto r = right.tick(gpio_get_level(GPIO_NUM_40) == 0, now, false);
    if (l == live::KeyAction::click || l == live::KeyAction::repeat) adjust_volume(-5);
    if (r == live::KeyAction::click || r == live::KeyAction::repeat) adjust_volume(5);
    uint64_t revision, saved;
    { Guard lock;
      runtime.volume_hud.update(left.down() || right.down(), now);
      revision = runtime.volume_revision; saved = runtime.volume_saved_revision;
    }
    if (revision != attempted) { attempted = revision; last_change = now; }
    if (revision != saved && now - last_change >= 1500) {
      persist_volume(); last_change = now; // Coalesce held keys; retry failed commits slowly.
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
}
#endif
void power_boot_guard() {
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
  middle_input();
  nvs_handle_t h; uint8_t off = 0;
  auto err = nvs_open("chengge", NVS_READONLY, &h);
  if (err == ESP_OK) {
    err = nvs_get_u8(h, "power_off", &off); nvs_close(h);
    if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) off = 1;
  } else if (err != ESP_ERR_NVS_NOT_FOUND) off = 1;
  if (!off) return;
  // USB reconnect, watchdog/reset and power restoration do not clear the off latch.
  bool deliberate = gpio_get_level(GPIO_NUM_0) == 0;
  for (unsigned i = 0; deliberate && i < 100; ++i) {
    vTaskDelay(pdMS_TO_TICKS(10)); deliberate = gpio_get_level(GPIO_NUM_0) == 0;
  }
  if (deliberate && latch(false)) {
    ESP_ERROR_CHECK(rtc_gpio_hold_dis(GPIO_NUM_21));
    ESP_ERROR_CHECK(rtc_gpio_init(GPIO_NUM_21));
    ESP_ERROR_CHECK(rtc_gpio_set_direction(GPIO_NUM_21, RTC_GPIO_MODE_OUTPUT_ONLY));
    ESP_ERROR_CHECK(rtc_gpio_set_level(GPIO_NUM_21, 1));
    return;
  }
  sleep_off();
#endif
}
void start_controls() {
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
  gpio_config_t c{}; c.pin_bit_mask = (1ULL << 0) | (1ULL << 39) | (1ULL << 40);
  c.mode = GPIO_MODE_INPUT; c.pull_up_en = GPIO_PULLUP_ENABLE;
  ESP_ERROR_CHECK(gpio_config(&c));
  if (xTaskCreate(controls_task, "live_keys", 6144, nullptr, 2, nullptr) != pdPASS) {
    Guard lock; ++runtime.config_errors; runtime.reason = "按键任务启动失败";
  }
#endif
}
