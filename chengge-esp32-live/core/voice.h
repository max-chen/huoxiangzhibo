#pragma once
#include "config.h"
#include <algorithm>
namespace live {
// tts_enabled selects the optional cloud service, never disables local fallback.
inline bool cloud_voice(const Config &c) {
  return c.tts_enabled && !c.tts_key.empty() && (c.tts_provider == "minimax" || !c.tts_region.empty());
}
inline unsigned local_voice_speed(unsigned rate) {
  return 3 + (std::clamp(rate, 100u, 150u) - 100 + 24) / 25;
}
}
