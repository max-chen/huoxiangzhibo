#pragma once
#include "cJSON.h"
#include "minimax.h"
#include <cstring>
namespace live {
inline bool minimax_event(const std::string &text, uint8_t *pcm, size_t cap, size_t &size, bool &terminal) {
    if (terminal || text.find("\\u0000") != std::string::npos ||
        !live::valid_utf8({reinterpret_cast<const uint8_t *>(text.data()), text.size()})) return false;
    auto root = cJSON_ParseWithOpts(text.c_str(), nullptr, true);
    if (!root) return false;
    auto base = cJSON_GetObjectItemCaseSensitive(root, "base_resp");
    auto code = cJSON_GetObjectItemCaseSensitive(base, "status_code");
    auto data = cJSON_GetObjectItemCaseSensitive(root, "data");
    auto status = cJSON_GetObjectItemCaseSensitive(data, "status");
    auto audio = cJSON_GetObjectItemCaseSensitive(data, "audio");
    bool ok = cJSON_IsNumber(code) && code->valuedouble == 0 && cJSON_IsNumber(status) &&
      (status->valuedouble == 1 || status->valuedouble == 2);
    if (ok && audio && !cJSON_IsNull(audio))
      ok = cJSON_IsString(audio) && live::append_pcm_hex(audio->valuestring, pcm, cap, size);
    if (ok && status->valuedouble == 2) {
      auto extra = cJSON_GetObjectItemCaseSensitive(root, "extra_info");
      auto rate = cJSON_GetObjectItemCaseSensitive(extra, "audio_sample_rate");
      auto channels = cJSON_GetObjectItemCaseSensitive(extra, "audio_channel");
      auto format = cJSON_GetObjectItemCaseSensitive(extra, "audio_format");
      ok = cJSON_IsNumber(rate) && rate->valuedouble == 16000 && cJSON_IsNumber(channels) &&
        channels->valuedouble == 1 && cJSON_IsString(format) && !strcmp(format->valuestring, "pcm");
      terminal = ok;
    }
    cJSON_Delete(root); return ok;
  }
}
