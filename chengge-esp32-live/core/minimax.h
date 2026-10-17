#pragma once
#include "protocol.h"
#include <functional>
namespace live {
// Bounded SSE framing; no unbounded HTTP response/hex JSON accumulation.
class Sse {
  std::string line_, event_;
  size_t total_ = 0;
  bool bad_ = false;
  bool line(const std::function<bool(const std::string &)> &consume);
public:
  static constexpr size_t MAX_EVENT = 256 * 1024;
  bool feed(Bytes bytes, const std::function<bool(const std::string &)> &consume);
  bool complete() const { return !bad_ && line_.empty() && event_.empty(); }
};
bool append_pcm_hex(const std::string &hex, uint8_t *out, size_t capacity, size_t &used);
}
