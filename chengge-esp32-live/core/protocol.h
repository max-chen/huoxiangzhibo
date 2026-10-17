#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace live {
constexpr size_t MAX_WIRE = 128 * 1024, MAX_EXPANDED = 512 * 1024, MAX_TEXT = 4096;
struct Bytes {
  const uint8_t *p = nullptr;
  size_t n = 0;
};
struct Field {
  uint32_t tag;
  unsigned wire;
  uint64_t scalar = 0;
  Bytes data{};
};
class Proto {
public:
  explicit Proto(Bytes input);
  const std::vector<Field> &all() const { return fields_; }
  const Field *find(uint32_t tag) const;
  Bytes bytes(uint32_t tag) const;
  uint64_t number(uint32_t tag, uint64_t fallback = 0) const;
  bool has(uint32_t tag) const { return find(tag) != nullptr; }
  std::string text(uint32_t tag, size_t max = MAX_TEXT, bool *truncated = nullptr) const;

private:
  std::vector<Field> fields_;
};
struct Event {
  std::string type, event_id, room_id, user_id, nickname, content;
  uint64_t platform_time = 0, received_time = 0, sequence = 0;
  bool truncated = false, duplicate = false;
  std::string gift_id, gift_name, group_id, recipient_id, quantity_mode = "unknown";
  uint64_t quantity = 0, increment = 0, unit_diamonds = 0;
  bool quantity_known = false, increment_known = false, unit_known = false, repeat_end = false;
  std::string reply, reply_status;
};
Event decode_event(const std::string &method, Bytes payload, uint64_t message_id,
                   const std::string &room);
struct Packet {
  uint64_t log_id = 0;
  bool need_ack = false;
  std::string ack;
  std::vector<Event> events;
  unsigned unsupported = 0;
};
Packet decode_packet(Bytes wire, const std::string &room);
std::vector<uint8_t> push_frame(const std::string &type, const std::string &payload = "",
                                uint64_t log_id = 0);
std::vector<uint8_t> inflate_gzip(Bytes input);
std::string id(uint64_t value);
bool valid_utf8(Bytes input);
} // namespace live
