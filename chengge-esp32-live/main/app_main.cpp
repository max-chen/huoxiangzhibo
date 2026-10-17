#include "app.h"
#include "json_memory.h"
#include "display.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include <cstdio>
extern "C" void app_main() {
  init_json_memory();
  state_mutex = xSemaphoreCreateMutex();
  if (!state_mutex)
    abort();
  // Preserve configured secrets on NVS errors: never auto-erase the chip.
  ESP_ERROR_CHECK(nvs_flash_init());
  power_boot_guard();
  load_settings();
  const int64_t sign_start = esp_timer_get_time();
  const bool native_signer = signer_available();
  printf("CHENGGE_SIGNER profile=native-experimental-frontier-v1 self_test=%d self_test_us=%lld "
         "platform_acceptance_on_board_verified=0\n", native_signer ? 1 : 0,
         static_cast<long long>(esp_timer_get_time() - sign_start));
  start_display();
  uint32_t flash_size = 0;
  ESP_ERROR_CHECK(esp_flash_get_size(nullptr, &flash_size));
  printf("\nCHENGGE_BOOT flash_bytes=%lu psram_total=%u psram_free=%u internal_free=%u "
         "native_signer=%d audio_ready=0\n",
         static_cast<unsigned long>(flash_size),
         static_cast<unsigned>(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)),
         static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
         static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
         signer_available() ? 1 : 0);
  if (flash_size < 16 * 1024 * 1024 ||
      heap_caps_get_total_size(MALLOC_CAP_SPIRAM) < 7 * 1024 * 1024) {
    set_state("unsupported_board",
              "该固件目标为 ESP32-S3、8MB PSRAM、16MB Flash；资源不足，采集禁用。");
    start_network();
    start_dashboard();
    return;
  }
  bool storage = start_records();
  start_audio();
  start_network();
  start_dashboard();
  start_controls();
  if (storage) {
    start_assistant();
    start_collector();
  }
  printf("CHENGGE_READY storage_ready=%d dashboard_started=1 psram_free=%u internal_free=%u\n",
         storage ? 1 : 0,
         static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
         static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
}
