#include "audio.h"
#include <cstring>
#include <stdexcept>
namespace live {
std::string tts_url(const Config &c) {
  validate_config(c);
  if (c.tts_region.empty()) throw std::runtime_error("未配置语音区域");
  return "https://" + c.tts_region + ".tts.speech.microsoft.com/cognitiveservices/v1";
}
std::string tts_ssml(const Config &c, const std::string &text) {
  validate_config(c);
  if (text.empty() || text.size() > 1024 || !valid_utf8({reinterpret_cast<const uint8_t *>(text.data()), text.size()}))
    throw std::runtime_error("无效播报文本");
  std::string escaped;
  for (unsigned char ch : text) {
    switch (ch) {
    case '&': escaped += "&amp;"; break;
    case '<': escaped += "&lt;"; break;
    case '>': escaped += "&gt;"; break;
    case '\"': escaped += "&quot;"; break;
    case '\'': escaped += "&apos;"; break;
    default: escaped += (ch < 32 && ch != '\n' && ch != '\t' && ch != '\r') ? ' ' : ch;
    }
  }
  return "<speak version=\"1.0\" xmlns=\"http://www.w3.org/2001/10/synthesis\" xml:lang=\"zh-CN\"><voice name=\"" +
    c.tts_voice + "\"><prosody rate=\"+" + std::to_string(c.speech_rate - 100) + "%\">" + escaped + "</prosody></voice></speak>";
}
bool valid_pcm(Bytes pcm) {
  if (!pcm.p || pcm.n < 320 || pcm.n > AUDIO_MAX_BYTES || pcm.n % 2) return false;
  // A raw PCM sample may start with any byte, including '<', '{' or '['.
  // Detect common container headers only; HTTP status/type checks are also required.
  if ((!std::memcmp(pcm.p, "RIFF", 4) && !std::memcmp(pcm.p + 8, "WAVE", 4)) ||
      !std::memcmp(pcm.p, "ID3", 3)) return false;
  return true;
}
int16_t scale_pcm(int16_t sample, unsigned volume) {
  if (volume > 70) volume = 70;
  return static_cast<int16_t>(static_cast<int32_t>(sample) * static_cast<int32_t>(volume) / 100);
}
} // namespace live
