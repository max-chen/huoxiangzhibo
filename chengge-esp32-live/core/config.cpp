#include "config.h"
#include "room.h"
#include <stdexcept>
namespace live {
void validate_config(const Config &c) {
  if (c.ssid.size() > 32 || c.wifi_password.size() > 63 ||
      (!c.wifi_password.empty() && c.wifi_password.size() < 8) || c.room_url.size() > 1024 ||
      c.deepseek_key.size() > 256 || c.products.size() > 16384 || c.tts_key.size() > 256 ||
      c.tts_region.size() > 32 || c.volume > 70 || c.speech_rate < 100 || c.speech_rate > 150)
    throw std::runtime_error("配置长度超限；商品资料最多16KB，Wi-Fi密码8至63字节");
  for (const auto *s : {&c.ssid, &c.wifi_password, &c.room_url, &c.deepseek_key, &c.products, &c.tts_key, &c.tts_region, &c.tts_voice, &c.tts_provider, &c.minimax_voice})
    if (!valid_utf8({reinterpret_cast<const uint8_t *>(s->data()), s->size()}))
      throw std::runtime_error("配置必须为无NUL的UTF-8文本");
  for (const auto *key : {&c.deepseek_key, &c.tts_key})
    for (unsigned char ch : *key)
      if (ch < 33 || ch > 126) throw std::runtime_error("API密钥只允许无空白的ASCII字符");
  // Region is a single fixed-host label, never a URL or arbitrary relay.
  for (char ch : c.tts_region)
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')))
      throw std::runtime_error("语音区域只允许小写字母和数字");
  if (c.tts_voice != "zh-CN-YunxiNeural" && c.tts_voice != "zh-CN-XiaoxiaoNeural")
    throw std::runtime_error("不支持的语音音色");

  if (c.tts_provider != "azure" && c.tts_provider != "minimax")
    throw std::runtime_error("不支持的语音服务");
  if (c.minimax_voice != "male-qn-jingying" && c.minimax_voice != "male-qn-qingse" &&
      c.minimax_voice != "female-chengshu" && c.minimax_voice != "female-tianmei")
    throw std::runtime_error("不支持的MiniMax音色");
  if (!c.room_url.empty())
    parse_link(c.room_url);
}
std::vector<uint8_t> encode_config(const Config &c) {
  validate_config(c);
  std::vector<uint8_t> b{'C', 'G', 'L', '3', uint8_t(c.auto_reply)};
  for (const auto *s : {&c.ssid, &c.wifi_password, &c.room_url, &c.deepseek_key, &c.products}) {
    uint32_t n = s->size();
    for (unsigned i = 0; i < 4; i++)
      b.push_back(uint8_t(n >> (i * 8)));
    b.insert(b.end(), s->begin(), s->end());
  }
  b.push_back(uint8_t(c.tts_enabled));
  b.push_back(uint8_t(c.volume));
  b.push_back(uint8_t(c.speech_rate));
  for (const auto *s : {&c.tts_key, &c.tts_region, &c.tts_voice, &c.tts_provider, &c.minimax_voice}) {
    uint32_t n = s->size();
    for (unsigned i = 0; i < 4; i++) b.push_back(uint8_t(n >> (i * 8)));
    b.insert(b.end(), s->begin(), s->end());
  }
  return b;
}
Config decode_config(Bytes b) {
  if (b.n < 25 || b.n > 20000 || b.p[0] != 'C' || b.p[1] != 'G' || b.p[2] != 'L' || (b.p[3] != '1' && b.p[3] != '2' && b.p[3] != '3') ||
      b.p[4] > 1)
    throw std::runtime_error("无效配置格式");
  Config c;
  c.auto_reply = b.p[4];
  size_t pos = 5;
  for (auto *s : {&c.ssid, &c.wifi_password, &c.room_url, &c.deepseek_key, &c.products}) {
    if (b.n - pos < 4)
      throw std::runtime_error("配置截断");
    uint32_t n = 0;
    for (unsigned i = 0; i < 4; i++)
      n |= uint32_t(b.p[pos++]) << (i * 8);
    if (n > b.n - pos)
      throw std::runtime_error("配置截断");
    s->assign(reinterpret_cast<const char *>(b.p + pos), n);
    pos += n;
  }
  if (b.p[3] != '3') c.tts_provider = "azure"; // Legacy key must never be sent to MiniMax.
  if (b.p[3] >= '2') {
    if (b.n - pos < 3 || b.p[pos] > 1) throw std::runtime_error("语音配置截断");
    c.tts_enabled = b.p[pos++]; c.volume = b.p[pos++]; c.speech_rate = b.p[pos++];
    for (auto *s : {&c.tts_key, &c.tts_region, &c.tts_voice}) {
      if (b.n - pos < 4) throw std::runtime_error("语音配置截断");
      uint32_t n = 0;
      for (unsigned i = 0; i < 4; i++) n |= uint32_t(b.p[pos++]) << (i * 8);
      if (n > b.n - pos) throw std::runtime_error("语音配置截断");
      s->assign(reinterpret_cast<const char *>(b.p + pos), n); pos += n;
    }
  }
  if (b.p[3] == '3') {
    for (auto *s : {&c.tts_provider, &c.minimax_voice}) {
      if (b.n - pos < 4) throw std::runtime_error("语音配置截断");
      uint32_t n = 0;
      for (unsigned i = 0; i < 4; ++i) n |= uint32_t(b.p[pos++]) << (i * 8);
      if (n > b.n - pos) throw std::runtime_error("语音配置截断");
      s->assign(reinterpret_cast<const char *>(b.p + pos), n); pos += n;
    }
  }
  if (pos != b.n)
    throw std::runtime_error("配置含多余数据");
  validate_config(c);
  return c;
}
} // namespace live
