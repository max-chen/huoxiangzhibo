#include "signature.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <sstream>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
static bool md5(const uint8_t *data, size_t size, uint8_t *out) {
  return CC_MD5(data, static_cast<CC_LONG>(size), out) != nullptr;
}
#else
#include <openssl/evp.h>
static bool md5(const uint8_t *data, size_t size, uint8_t *out) {
  unsigned int n = 0;
  return EVP_Digest(data, size, out, &n, EVP_md5(), nullptr) == 1 && n == 16;
}
#endif
static bool fail_md5(const uint8_t *, size_t, uint8_t *) { return false; }
int main(int argc, char **argv) {
  assert(live::signature_self_test(md5));
  if (argc == 5 && std::string(argv[1]) == "--url") {
    std::string signature;
    assert(live::douyin_signature(argv[2], argv[3], 1, {0x80000000U, 0x80000000U, 0x80000000U}, md5, signature));
    std::cout << live::douyin_websocket_url(argv[2], argv[3], signature, argv[4]) << '\n';
    return 0;
  }
  assert(argc == 3);
  std::ifstream in(argv[1]);
  assert(in.good());
  std::string hex, expected, out;
  uint32_t seq, a, b, c;
  unsigned vectors = 0;
  while (in >> hex >> seq >> a >> b >> c >> expected) {
    assert(hex.size() == 32);
    std::array<uint8_t, 16> stub{};
    for (size_t i = 0; i < stub.size(); ++i)
      stub[i] = static_cast<uint8_t>(std::stoul(hex.substr(2 * i, 2), nullptr, 16));
    assert(live::signature_from_stub(stub, seq, {a, b, c}, md5, out));
    if (out != expected) {
      std::cerr << "vector " << vectors << " expected=" << expected << " actual=" << out << '\n';
      return 1;
    }
    ++vectors;
  }
  assert(vectors == 1024);
  std::ifstream canonical(argv[2]);
  assert(canonical.good());
  std::string r, v, expected_stub;
  unsigned canonical_vectors = 0;
  while (canonical >> r >> v >> seq >> a >> b >> c >> expected_stub >> expected) {
    const auto text = live::signature_input(r, v);
    std::array<uint8_t, 16> digest{};
    assert(md5(reinterpret_cast<const uint8_t *>(text.data()), text.size(), digest.data()));
    constexpr char digits[] = "0123456789abcdef";
    std::string actual_stub;
    for (auto byte : digest) { actual_stub += digits[byte >> 4]; actual_stub += digits[byte & 15]; }
    assert(actual_stub == expected_stub);
    assert(live::douyin_signature(r, v, seq, {a, b, c}, md5, out));
    assert(out == expected);
    ++canonical_vectors;
  }
  assert(canonical_vectors == 64);
  const std::string room = "7392091211001140287", visitor = "7319483754668557238";
  const std::string input = "live_id=1,aid=6383,version_code=180800,webcast_sdk_version=1.0.14-beta.0,room_id=" +
     room + ",sub_room_id=,sub_channel_id=,did_rule=3,user_unique_id=" + visitor +
     ",device_platform=web,device_type=,ac=,identity=audience";
  assert(live::signature_input(room, visitor) == input);
  assert(live::douyin_signature(room, visitor, 1, {0,0,0}, md5, out));
  const auto url = live::douyin_websocket_url(room, visitor, out,
      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/131.0.0.0");
  assert(url.find("room_id=" + room) != std::string::npos);
  assert(url.find("user_unique_id=" + visitor) != std::string::npos);
  assert(url.find("webcast_sdk_version=1.0.14-beta.0") != std::string::npos);
  assert(url.find("browser_version=5.0%20") != std::string::npos);
  assert(url.find(' ') == std::string::npos);
  const auto escaped = live::douyin_websocket_url(room, visitor, "fZCpNb7LVQlk+/vk", "Mozilla/5.0");
  assert(escaped.find("signature=fZCpNb7LVQlk%2B%2Fvk") != std::string::npos);
  for (const auto &bad : {"", "123&aid=9", " 123", "123\n", "123456789012345678901", "房间"}) {
    out = "stale";
    assert(!live::douyin_signature(bad, visitor, 1, {0,0,0}, md5, out) && out.empty());
    assert(!live::douyin_signature(room, bad, 1, {0,0,0}, md5, out) && out.empty());
  }
  out = "stale";
  assert(!live::douyin_signature(room, visitor, 1, {0,0,0}, fail_md5, out) && out.empty());
  out = "stale";
  assert(!live::signature_from_stub({}, 1, {0,0,0}, nullptr, out) && out.empty());
  assert(!live::signature_self_test(fail_md5));
  assert(live::douyin_websocket_url(room, visitor, "wrong", "Mozilla/5.0").empty());
  std::cout << "Native signature: " << vectors << " stub vectors + " << canonical_vectors << " canonical vectors + input/failure/URL checks PASS\n";
}
