#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace live {
// This is an experimental protocol-compatibility signer, not a cryptographic
// security primitive or an official Douyin API. No JS runtime or remote signer.
using Md5Function = bool (*)(const uint8_t *, size_t, uint8_t *);
struct SignatureEntropy {
  uint32_t header, payload, key;
};
std::string signature_input(const std::string &room, const std::string &visitor);
// Sequence is session-local and masked to six bits by the wire format.
bool signature_from_stub(const std::array<uint8_t, 16> &stub, uint8_t sequence,
                         SignatureEntropy entropy, Md5Function md5, std::string &out);
bool douyin_signature(const std::string &room, const std::string &visitor, uint8_t sequence,
                      SignatureEntropy entropy, Md5Function md5, std::string &out);
std::string douyin_websocket_url(const std::string &room, const std::string &visitor,
                                const std::string &signature, const std::string &user_agent);
bool signature_self_test(Md5Function md5);
} // namespace live
