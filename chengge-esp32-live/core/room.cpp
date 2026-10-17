#include "room.h"
#include <cctype>
#include <stdexcept>
namespace live {
static bool digits(const std::string &s) {
  if (s.empty() || s.size() > 20)
    return false;
  for (auto c : s)
    if (c < '0' || c > '9')
      return false;
  return true;
}
std::string parse_link(const std::string &input) {
  if (digits(input))
    return input;
  const std::string prefix = "https://live.douyin.com/";
  if (input.compare(0, prefix.size(), prefix) != 0)
    throw std::runtime_error("仅支持 https://live.douyin.com/数字房间号");
  auto end = input.find_first_of("?#", prefix.size());
  std::string rid =
      input.substr(prefix.size(), end == std::string::npos ? end : end - prefix.size());
  if (!digits(rid))
    throw std::runtime_error("无效直播地址");
  return rid;
}
static std::string quoted_number(const std::string &text, size_t pos) {
  while (pos < text.size() &&
         (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n'))
    ++pos;
  if (pos >= text.size() || text[pos] != '"')
    return "";
  auto end = text.find('"', pos + 1);
  if (end == std::string::npos)
    return "";
  auto s = text.substr(pos + 1, end - pos - 1);
  return digits(s) ? s : "";
}
void RoomScanner::feed(const char *data, size_t n) {
  // Unescape the JSON quote layer. Keep 2 KiB overlap for tokens crossing chunks.
  std::string raw = tail_;
  raw.append(data, n);
  std::string s;
  s.reserve(raw.size());
  for (size_t i = 0; i < raw.size(); i++) {
    if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '"')
      continue;
    s += raw[i];
  }
  size_t pos = 0;
  while ((pos = s.find("\"roomId\":", pos)) != std::string::npos) {
    auto room = quoted_number(s, pos + 9);
    if (!room.empty()) {
      // Only an adjacent field is accepted. Never bind roomId from one JSON
      // object to web_rid from a nearby recommendation or another object.
      auto start = s.find('"', pos + 9);
      auto next = start + room.size() + 2;
      auto space = [&]() {
        while (next < s.size() &&
               (s[next] == ' ' || s[next] == '\n' || s[next] == '\r' || s[next] == '\t'))
          ++next;
      };
      space();
      if (next < s.size() && s[next] == ',') {
        ++next;
        space();
        if (s.compare(next, 10, "\"web_rid\":") == 0 && quoted_number(s, next + 10) == rid_) {
          if (!room_.room_id.empty() && room_.room_id != room)
            ambiguous_ = true;
          if (!ambiguous_)
            room_.room_id = room;
          else
            room_.room_id.clear();
        }
      }
    }
    pos += 9;
  }
  if (room_.visitor_id.empty()) {
    auto p = s.find("\"user_unique_id\":");
    if (p != std::string::npos)
      room_.visitor_id = quoted_number(s, p + 17);
  }
  tail_ = raw.substr(raw.size() > 2048 ? raw.size() - 2048 : 0);
}
} // namespace live
