#pragma once
#include <string>
namespace live {
std::string parse_link(const std::string &input);
struct Room {
  std::string room_id, visitor_id;
};
// Bounded stream parser: never stores the full live HTML page.
class RoomScanner {
public:
  explicit RoomScanner(std::string web_rid) : rid_(std::move(web_rid)) {}
  void feed(const char *data, size_t size);
  const Room &result() const { return room_; }

private:
  std::string rid_, tail_;
  Room room_;
  bool ambiguous_ = false;
};
} // namespace live
