#include "protocol.h"
#include "chengge_miniz.h"
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
namespace live {
static void fail(const char *s) { throw std::runtime_error(s); }
static uint64_t varint(Bytes b, size_t &pos) {
  uint64_t v = 0;
  for (unsigned i = 0; i < 10; i++) {
    if (pos >= b.n)
      fail("truncated varint");
    uint8_t c = b.p[pos++];
    if (i == 9 && c > 1)
      fail("varint overflow");
    v |= uint64_t(c & 127) << (i * 7);
    if (!(c & 128))
      return v;
  }
  fail("varint overflow");
  return 0;
}
Proto::Proto(Bytes b) {
  if (b.n > MAX_EXPANDED)
    fail("protobuf bound");
  size_t pos = 0;
  while (pos < b.n) {
    uint64_t key = varint(b, pos);
    uint64_t tag = key >> 3;
    unsigned wire = key & 7;
    if (!tag || tag >= (1u << 29) || fields_.size() >= 16384)
      fail("protobuf tag/count");
    Field f{uint32_t(tag), wire};
    if (wire == 0)
      f.scalar = varint(b, pos);
    else if (wire == 1 || wire == 2 || wire == 5) {
      uint64_t n = wire == 2 ? varint(b, pos) : (wire == 1 ? 8 : 4);
      if (n > b.n - pos)
        fail("protobuf length");
      f.data = {b.p + pos, size_t(n)};
      pos += n;
    } else
      fail("unsupported wire");
    fields_.push_back(f);
  }
}
const Field *Proto::find(uint32_t tag) const {
  for (auto it = fields_.rbegin(); it != fields_.rend(); ++it)
    if (it->tag == tag)
      return &*it;
  return nullptr;
}
Bytes Proto::bytes(uint32_t tag) const {
  auto f = find(tag);
  if (!f)
    return {};
  if (f->wire != 2)
    fail("bytes wire");
  return f->data;
}
uint64_t Proto::number(uint32_t tag, uint64_t fallback) const {
  auto f = find(tag);
  if (!f)
    return fallback;
  if (f->wire == 0)
    return f->scalar;
  if (f->wire != 2 || !f->data.n || f->data.n > 20)
    fail("scalar wire");
  uint64_t n = 0;
  for (size_t i = 0; i < f->data.n; i++) {
    auto c = f->data.p[i];
    if (c < '0' || c > '9' || n > (UINT64_MAX - (c - '0')) / 10)
      fail("scalar overflow");
    n = n * 10 + c - '0';
  }
  return n;
}
bool valid_utf8(Bytes b) {
  for (size_t i = 0; i < b.n;) {
    uint8_t c = b.p[i++];
    if (c < 128) {
      if (!c)
        return false;
      continue;
    }
    unsigned n;
    uint32_t v, min;
    if (c >= 0xc2 && c <= 0xdf) {
      n = 1;
      v = c & 31;
      min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      n = 2;
      v = c & 15;
      min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      n = 3;
      v = c & 7;
      min = 0x10000;
    } else
      return false;
    if (n > b.n - i)
      return false;
    for (unsigned j = 0; j < n; j++) {
      c = b.p[i++];
      if ((c & 0xc0) != 0x80)
        return false;
      v = (v << 6) | (c & 63);
    }
    if (v < min || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff))
      return false;
  }
  return true;
}
std::string Proto::text(uint32_t tag, size_t max, bool *truncated) const {
  Bytes b = bytes(tag);
  if (!valid_utf8(b))
    fail("invalid utf8");
  size_t n = b.n;
  if (n > max) {
    n = max;
    while (n && (b.p[n] & 0xc0) == 0x80)
      --n;
    if (truncated)
      *truncated = true;
  }
  return n ? std::string(reinterpret_cast<const char *>(b.p), n) : "";
}
std::string id(uint64_t n) { return n ? std::to_string(n) : ""; }
static bool flag(const Proto &p, unsigned tag) {
  auto n = p.number(tag);
  if (n > 1)
    fail("invalid flag");
  return n == 1;
}
Event decode_event(const std::string &method, Bytes b, uint64_t message_id,
                   const std::string &room) {
  Event e;
  Proto p(b), common(p.bytes(1));
  bool gift = method == "WebcastGiftMessage";
  Proto user(p.bytes(gift ? 7 : 2));
  e.event_id = id(message_id ? message_id : common.number(2));
  e.room_id = id(common.number(3));
  if (e.room_id.empty())
    e.room_id = room;
  if (!room.empty() && !e.room_id.empty() && e.room_id != room)
    fail("room mismatch");
  e.platform_time = common.number(4);
  e.user_id = id(user.number(1));
  e.nickname = user.text(3, 192, &e.truncated);
  if (e.nickname.empty())
    e.nickname = "观众";
  if (method == "WebcastChatMessage") {
    e.type = "danmaku";
    e.content = p.text(3, MAX_TEXT, &e.truncated);
  } else if (method == "WebcastMemberMessage") {
    e.content = p.text(11, MAX_TEXT, &e.truncated);
    bool entry = p.has(10) ? p.number(10) == 1
                           : (e.content.find("进入直播间") != std::string::npos ||
                              e.content.find("entered the room") != std::string::npos);
    e.type = entry ? "enter" : "member";
    if (e.content.empty())
      e.content = entry ? "进入直播间" : "成员变动（进场未确认）";
    if (e.user_id.empty())
      e.user_id = id(p.number(12));
  } else if (gift) {
    e.type = "gift";
    Proto g(p.bytes(15)), recipient(p.bytes(8));
    e.recipient_id = id(recipient.number(1));
    e.gift_id = id(p.number(2, g.number(5)));
    e.gift_name = g.text(16, 192, &e.truncated);
    if (e.gift_name.empty())
      e.gift_name = "未知礼物";
    e.group_id = id(p.number(11));
    e.quantity_known = p.has(5);
    e.quantity = p.number(5);
    e.repeat_end = flag(p, 9);
    e.unit_known = g.has(12);
    e.unit_diamonds = g.number(12);
    auto group_count = p.number(4);
    if (e.quantity_known && group_count <= 1 && g.has(10)) {
      if (flag(g, 10) && !e.group_id.empty())
        e.quantity_mode = "cumulative";
      else if (!flag(g, 10))
        e.quantity_mode = "increment";
    }
  } else
    fail("unsupported event");
  return e;
}
static uint32_t crc(Bytes b) {
  uint32_t c = ~0u;
  for (size_t i = 0; i < b.n; i++) {
    c ^= b.p[i];
    for (int j = 0; j < 8; j++)
      c = (c >> 1) ^ (0xedb88320u & uint32_t(-int(c & 1)));
  }
  return ~c;
}
static uint32_t le32(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
std::vector<uint8_t> inflate_gzip(Bytes b) {
  if (b.n < 18 || b.p[0] != 31 || b.p[1] != 139 || b.p[2] != 8 || (b.p[3] & 0xe0))
    fail("invalid gzip");
  size_t pos = 10, end = b.n - 8;
  unsigned flags = b.p[3];
  if (flags & 4) {
    if (pos + 2 > end)
      fail("gzip extra");
    size_t n = b.p[pos] | size_t(b.p[pos + 1]) << 8;
    pos += 2;
    if (n > end - pos)
      fail("gzip extra");
    pos += n;
  }
  for (unsigned f : {8u, 16u})
    if (flags & f) {
      while (pos < end && b.p[pos])
        ++pos;
      if (pos >= end)
        fail("gzip name");
      ++pos;
    }
  if (flags & 2) {
    if (pos + 2 > end)
      fail("gzip hcrc");
    if ((crc({b.p, pos}) & 65535) != (b.p[pos] | uint32_t(b.p[pos + 1]) << 8))
      fail("gzip hcrc");
    pos += 2;
  }
  if (pos >= end)
    fail("gzip body");
  size_t n = le32(b.p + end + 4);
  if (n > MAX_EXPANDED)
    fail("gzip expansion bound");
  std::vector<uint8_t> out(n ? n : 1);
  // The inflater state is over 8KiB: keep it off the 12KiB ESP32 decoder stack.
  // RAII also releases it on malformed-stream exceptions.
  auto d = std::make_unique<tinfl_decompressor>();
  tinfl_init(d.get());
  size_t input = end - pos, output = out.size();
  auto status = tinfl_decompress(d.get(), b.p + pos, &input, out.data(), out.data(), &output,
                                 TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
  if (status != TINFL_STATUS_DONE || input != end - pos || output != n ||
      crc({out.data(), n}) != le32(b.p + end))
    fail("gzip integrity");
  out.resize(n);
  return out;
}
Packet decode_packet(Bytes wire, const std::string &room) {
  if (wire.n > MAX_WIRE)
    fail("wire bound");
  Proto outer(wire);
  auto body = outer.bytes(8);
  Packet packet;
  packet.log_id = outer.number(2);
  if (!body.n)
    return packet;
  auto raw = inflate_gzip(body);
  Proto response({raw.data(), raw.size()});
  packet.need_ack = flag(response, 9);
  auto ack = response.bytes(5);
  if (ack.n > 4096)
    fail("ack bound");
  if (ack.n)
    packet.ack.assign(reinterpret_cast<const char *>(ack.p), ack.n);
  for (auto &field : response.all())
    if (field.tag == 1) {
      if (field.wire != 2)
        fail("message wire");
      Proto m(field.data);
      auto method = m.text(1, 128);
      if (method == "WebcastChatMessage" || method == "WebcastMemberMessage" ||
          method == "WebcastGiftMessage") {
        if (packet.events.size() >= 1024)
          fail("event bound");
        packet.events.push_back(decode_event(method, m.bytes(2), m.number(3), room));
      } else
        ++packet.unsupported;
    }
  return packet;
}
static void put(std::vector<uint8_t> &b, uint64_t n) {
  do {
    b.push_back(uint8_t(n & 127) | (n >= 128 ? 128 : 0));
    n >>= 7;
  } while (n);
}
static void bytes(std::vector<uint8_t> &b, unsigned tag, const std::string &s) {
  put(b, (tag << 3) | 2);
  put(b, s.size());
  b.insert(b.end(), s.begin(), s.end());
}
std::vector<uint8_t> push_frame(const std::string &type, const std::string &payload,
                                uint64_t log_id) {
  std::vector<uint8_t> b;
  if (log_id) {
    put(b, 2 << 3);
    put(b, log_id);
  }
  bytes(b, 7, type);
  if (!payload.empty())
    bytes(b, 8, payload);
  return b;
}
} // namespace live
