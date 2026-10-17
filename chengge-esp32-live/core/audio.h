#pragma once
#include "config.h"
namespace live {
constexpr size_t AUDIO_MAX_BYTES = 16000 * 2 * 30;
std::string tts_url(const Config &config);
std::string tts_ssml(const Config &config, const std::string &text);
bool valid_pcm(Bytes pcm);
int16_t scale_pcm(int16_t sample, unsigned volume);
} // namespace live
