#include "app.h"
#include "local_tts.h"
#include "esp_tts_voice_template.h"
#include "esp_heap_caps.h"
#include "psa/crypto.h"
#include <algorithm>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstring>

namespace { esp_tts_handle_t handle = nullptr; }
void local_tts_state(const char *s) { Guard lock; runtime.local_tts_state = s; }
bool local_voice_digest(const uint8_t digest[32]) {
  char hex[65];
  for (size_t i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", digest[i]);
  return std::strcmp(hex, LOCAL_VOICE_SHA) == 0;
}
esp_tts_handle_t local_tts_handle() {
  if (handle) return handle;
  { Guard lock; if (!runtime.storage_ready || runtime.local_tts_installing) return nullptr; }
  int fd = open(LOCAL_VOICE_PATH, O_RDONLY);
  if (fd < 0) { local_tts_state("model_missing"); return nullptr; }
  struct stat st{};
  if (fstat(fd, &st) || st.st_size != LOCAL_VOICE_SIZE) {
    close(fd); local_tts_state("model_invalid"); return nullptr;
  }
  auto data = static_cast<uint8_t *>(heap_caps_malloc(LOCAL_VOICE_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!data) { close(fd); local_tts_state("model_no_memory"); return nullptr; }
  local_tts_state("model_loading");
  size_t n = 0;
  while (n < LOCAL_VOICE_SIZE) {
    bool stop; { Guard lock; stop = runtime.shutting_down || runtime.paused; }
    if (stop) { close(fd); heap_caps_free(data); local_tts_state("model_loading_cancelled"); return nullptr; }
    auto got = read(fd, data + n, std::min(size_t(8192), LOCAL_VOICE_SIZE - n));
    if (got <= 0) break;
    n += got; vTaskDelay(1);
  }
  close(fd);
  uint8_t digest[32]{};
  size_t digest_len = 0;
  bool valid = n == LOCAL_VOICE_SIZE && psa_hash_compute(PSA_ALG_SHA_256, data, n, digest, sizeof(digest), &digest_len) == PSA_SUCCESS && digest_len == 32 && local_voice_digest(digest);
  if (!valid) { heap_caps_free(data); local_tts_state("model_invalid"); return nullptr; }
  auto voice = esp_tts_voice_set_init(&esp_tts_voice_template, data);
  if (voice && voice->sample_rate == 16000 && voice->bit_width == 16) handle = esp_tts_create(voice);
  if (!handle) {
    if (voice) esp_tts_voice_set_free(voice);
    heap_caps_free(data); local_tts_state("model_init_failed"); return nullptr;
  }
  // Voice structure and verified PSRAM data live for the worker's lifetime.
  { Guard lock; runtime.local_tts_ready = true; runtime.local_tts_state = "ready"; }
  printf("CHENGGE_LOCAL_TTS ready=1 model_bytes=%u sample_rate=16000 bit_width=16\n", unsigned(n));
  return handle;
}
