#include "minimax.h"
namespace live {
bool Sse::line(const std::function<bool(const std::string &)> &consume) {
  if (!line_.empty() && line_.back() == '\r') line_.pop_back();
  bool ok = true;
  if (line_.empty()) {
    if (!event_.empty()) { ok = consume(event_); event_.clear(); }
  } else if (line_.compare(0, 5, "data:") == 0) {
    size_t p = line_.size() > 5 && line_[5] == ' ' ? 6 : 5;
    if (event_.size() + line_.size() - p + 1 > MAX_EVENT) ok = false;
    else { if (!event_.empty()) event_ += '\n'; event_.append(line_, p, std::string::npos); }
  } else if (line_[0] != ':' && line_.compare(0, 6, "event:") != 0 &&
             line_.compare(0, 3, "id:") != 0 && line_.compare(0, 6, "retry:") != 0) ok = false;
  line_.clear(); return ok;
}
bool Sse::feed(Bytes b, const std::function<bool(const std::string &)> &consume) {
  if (bad_ || b.n > 4 * 1024 * 1024 - total_) return !(bad_ = true);
  total_ += b.n;
  for (size_t i = 0; i < b.n; ++i) {
    if (!b.p[i]) return !(bad_ = true);
    if (b.p[i] == '\n') { if (!line(consume)) return !(bad_ = true); }
    else { if (line_.size() >= MAX_EVENT) return !(bad_ = true); line_ += char(b.p[i]); }
  }
  return true;
}
bool append_pcm_hex(const std::string &h, uint8_t *out, size_t cap, size_t &used) {
  if (!out || used > cap || h.size() % 2 || h.size() / 2 > cap - used) return false;
  auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' :
    c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (char c : h) if (digit(c) < 0) return false;
  for (size_t i = 0; i < h.size(); i += 2) out[used++] = uint8_t(digit(h[i]) * 16 + digit(h[i+1]));
  return true;
}
}
