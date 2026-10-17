#pragma once
#include "esp_tts.h"
#include <cstddef>
#include <cstdint>
constexpr size_t LOCAL_VOICE_SIZE = 2938039;
constexpr const char *LOCAL_VOICE_SHA = "e4aaadc1566b984e3ffc47f654ff52ed3fb8f5af420ffb187bd8a8741706d382";
constexpr const char *LOCAL_VOICE_PATH = "/records/tts-voice.dat";
// Called exclusively by the audio worker; library state is not thread-safe.
esp_tts_handle_t local_tts_handle();
void local_tts_state(const char *state);
bool local_voice_digest(const uint8_t digest[32]);
