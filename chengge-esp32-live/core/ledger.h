#pragma once
#include "protocol.h"
#include <deque>
#include <map>
namespace live {
struct RecordCounts {
  uint64_t danmaku = 0, enters = 0, gifts = 0, members = 0;
  uint64_t evicted_rows = 0, dedup_evictions = 0;
  size_t retained_rows = 0;
};
class Ledger {
public:
  bool accept(Event &event);
  RecordCounts counts() const {
    return {danmaku, enters, gifts, members, evicted_rows, dedup_evictions, rows_.size()};
  }
  void reset();
  void update_reply(const std::string &room, const std::string &event_id, const std::string &text,
                    const std::string &status);
  const std::deque<Event> &rows() const { return rows_; }
  uint64_t duplicates = 0, evicted_rows = 0, combo_evictions = 0, dedup_evictions = 0;
  uint64_t danmaku = 0, enters = 0, members = 0, gifts = 0, unknown_gifts = 0,
           verified_gift_delta = 0;

private:
  std::deque<Event> rows_;
  std::deque<std::string> seen_;
  std::map<std::string, uint64_t> combos_;
  std::deque<std::string> combo_order_;
};
} // namespace live
