#pragma once
#include "protocol.h"
namespace live {
struct Config {
  std::string ssid, wifi_password, room_url, deepseek_key, products;
  bool auto_reply = false;
  std::string tts_key, tts_region, tts_voice = "zh-CN-YunxiNeural";
  std::string tts_provider = "minimax", minimax_voice = "male-qn-jingying";
  bool tts_enabled = false;
  unsigned volume = 25, speech_rate = 120;
};
void validate_config(const Config &config);
std::vector<uint8_t> encode_config(const Config &config);
Config decode_config(Bytes blob);
} // namespace live
