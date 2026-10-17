#include "signature.h"
#include <utility>

namespace live {
namespace {
constexpr char alphabet[] = "Dkdpgh4ZKsQB80/Mfvw36XI1R25+WUAlEi7NLboqYTOPuzmFjJnryx9HVGcaStCe";
bool valid_id(const std::string &id) {
  if (id.empty() || id.size() > 20) return false;
  for (char c : id) if (c < '0' || c > '9') return false;
  return true;
}
uint8_t scaled(uint32_t value, uint32_t range) {
  return static_cast<uint8_t>((uint64_t(value) * range) >> 32);
}
std::string percent_encode(const std::string &s) {
  constexpr char hex[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out += c;
    else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
  }
  return out;
}
} // namespace
std::string signature_input(const std::string &room, const std::string &visitor) {
  if (!valid_id(room) || !valid_id(visitor)) return {};
  // Order and empty values are part of the signed protocol input.
  return "live_id=1,aid=6383,version_code=180800,webcast_sdk_version=1.0.14-beta.0,room_id=" +
         room + ",sub_room_id=,sub_channel_id=,did_rule=3,user_unique_id=" + visitor +
         ",device_platform=web,device_type=,ac=,identity=audience";
}
bool signature_from_stub(const std::array<uint8_t, 16> &stub, uint8_t sequence,
                         SignatureEntropy entropy, Md5Function md5, std::string &out) {
  out.clear();
  std::array<uint8_t, 16> digest{};
  if (!md5 || !md5(stub.data(), stub.size(), digest.data())) return false;
  // Observed non-browser frontier profile: env=1, ub=14, no HTTP body.
  // 45 3f is the final pair of MD5(MD5(empty).binary), not an arbitrary stub.
  std::array<uint8_t, 10> payload{uint8_t(sequence & 63), 0, 1, 14, 0x45, 0x3f,
                                digest[14], digest[15], scaled(entropy.payload, 255), 0};
  for (size_t i = 0; i < payload.size() - 1; ++i) payload.back() ^= payload[i];
  const uint8_t key = scaled(entropy.key, 255);
  // Standard RC4 with a one-byte protocol key. This is protocol encoding, NOT
  // encryption suitable for protecting user data, passwords or API secrets.
  std::array<uint8_t, 256> state{};
  for (size_t i = 0; i < state.size(); ++i) state[i] = static_cast<uint8_t>(i);
  uint8_t j = 0;
  for (size_t i = 0; i < state.size(); ++i) {
    j = static_cast<uint8_t>(j + state[i] + key);
    std::swap(state[i], state[j]);
  }
  std::array<uint8_t, 12> wire{};
  wire[0] = uint8_t(0x40 | ((scaled(entropy.header, 100) & 1) << 4));
  wire[1] = key;
  uint8_t i = 0;
  j = 0;
  for (size_t n = 0; n < payload.size(); ++n) {
    ++i;
    j = static_cast<uint8_t>(j + state[i]);
    std::swap(state[i], state[j]);
    wire[n + 2] = payload[n] ^ state[static_cast<uint8_t>(state[i] + state[j])];
  }
  out.reserve(16);
  for (size_t n = 0; n < wire.size(); n += 3) {
    const uint32_t group = (uint32_t(wire[n]) << 16) | (uint32_t(wire[n + 1]) << 8) | wire[n + 2];
    for (int shift = 18; shift >= 0; shift -= 6) out += alphabet[(group >> shift) & 63];
  }
  return true;
}
bool douyin_signature(const std::string &room, const std::string &visitor, uint8_t sequence,
                      SignatureEntropy entropy, Md5Function md5, std::string &out) {
  out.clear();
  const std::string input = signature_input(room, visitor);
  std::array<uint8_t, 16> stub{};
  if (input.empty() || !md5 || !md5(reinterpret_cast<const uint8_t *>(input.data()), input.size(), stub.data()))
    return false;
  return signature_from_stub(stub, sequence, entropy, md5, out);
}
std::string douyin_websocket_url(const std::string &room, const std::string &visitor,
                                const std::string &signature, const std::string &user_agent) {
  if (!valid_id(room) || !valid_id(visitor) || signature.size() != 16 ||
      user_agent.size() < 8 || user_agent.size() > 1024) return {};
  for (char c : signature) if (std::string(alphabet).find(c) == std::string::npos) return {};
  std::string query;
  for (const auto &p : {std::make_pair("app_name", std::string("douyin_web")),
        {"version_code", "180800"}, {"webcast_sdk_version", "1.0.14-beta.0"},
        {"update_version_code", "1.0.14-beta.0"}, {"compress", "gzip"},
        {"device_platform", "web"}, {"cookie_enabled", "true"}, {"screen_width", "1536"},
        {"screen_height", "864"}, {"browser_language", "zh-CN"}, {"browser_platform", "Win32"},
        {"browser_name", "Mozilla"}, {"browser_version", user_agent.substr(8)},
        {"browser_online", "true"}, {"tz_name", "Asia/Shanghai"}, {"host", "https://live.douyin.com"},
        {"aid", "6383"}, {"live_id", "1"}, {"did_rule", "3"}, {"endpoint", "live_pc"},
        {"support_wrds", "1"}, {"user_unique_id", visitor}, {"im_path", "/webcast/im/fetch/"},
        {"identity", "audience"}, {"need_persist_msg_count", "15"}, {"insert_task_id", ""},
        {"live_reason", ""}, {"room_id", room}, {"heartbeatDuration", "0"}, {"signature", signature}}) {
    if (!query.empty()) query += '&';
    query += p.first;
    query += '=';
    query += percent_encode(p.second);
  }
  return "wss://webcast100-ws-web-lq.douyin.com/webcast/im/push/v2/?" + query;
}
bool signature_self_test(Md5Function md5) {
  std::string out;
  // Public deterministic algorithm vector; never submitted as a live event.
  return signature_from_stub({}, 1, {0x80000000U, 0x80000000U, 0x80000000U}, md5, out) &&
         out == "fZCpNb7LVQlkldvk" &&
         douyin_signature("7100000000000000000", "7300000000000000000", 1,
                          {0x80000000U, 0x80000000U, 0x80000000U}, md5, out) &&
         out == "fZCpNb7LVQlTJd3v";
}
} // namespace live
