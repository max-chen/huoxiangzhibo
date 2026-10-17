#pragma once
#include "cJSON.h"
#include "esp_heap_caps.h"

// A full 256-row events response has thousands of short JSON keys/values.
// malloc's <=32-byte preference otherwise consumes the FreeRTOS/FILE-lock pool.
// Set hooks once, before any JSON exists; cJSON_free and Delete use matching free.
static void *json_psram_malloc(size_t bytes) {
  return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static void init_json_memory() {
  if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) {
    cJSON_Hooks hooks{json_psram_malloc, heap_caps_free};
    cJSON_InitHooks(&hooks);
  }
}
