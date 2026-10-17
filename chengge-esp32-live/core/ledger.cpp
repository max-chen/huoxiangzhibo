#include "ledger.h"
#include <algorithm>
namespace live {
void Ledger::reset() { *this = Ledger{}; }
void Ledger::update_reply(const std::string &room, const std::string &event_id,
                          const std::string &text, const std::string &status) {
  for (auto &e : rows_)
    if (e.room_id == room && e.event_id == event_id) {
      e.reply = text;
      e.reply_status = status;
    }
}
static std::string key(const Event &e) { return e.room_id + "/" + e.type + "/" + e.event_id; }
bool Ledger::accept(Event &e) {
  if (!e.room_id.empty() && !e.event_id.empty()) {
    auto k = key(e);
    if (std::find(seen_.begin(), seen_.end(), k) != seen_.end()) {
      ++duplicates;
      e.duplicate = true;
      return false;
    }
    seen_.push_back(k);
    if (seen_.size() > 1024) {
      seen_.pop_front();
      ++dedup_evictions;
    }
  }
  if (e.type == "gift") {
    ++gifts;
    e.increment = 0;
    e.increment_known = false;
    bool scope = !e.room_id.empty() && !e.user_id.empty() && !e.gift_id.empty();
    if (e.quantity_known && scope && e.quantity_mode == "increment" && !e.event_id.empty()) {
      e.increment = e.quantity;
      e.increment_known = true;
    }
    if (e.quantity_known && scope && e.quantity_mode == "cumulative" && !e.group_id.empty()) {
      auto k =
          e.room_id + "/" + e.user_id + "/" + e.recipient_id + "/" + e.gift_id + "/" + e.group_id;
      auto found = combos_.find(k);
      if (found != combos_.end()) {
        e.increment = e.quantity > found->second ? e.quantity - found->second : 0;
        e.increment_known = true;
        found->second = std::max(found->second, e.quantity);
      } else {
        // First observation may include earlier unseen gifts. Do not invent a baseline.
        if (combos_.size() >= 128) {
          combos_.erase(combo_order_.front());
          combo_order_.pop_front();
          ++combo_evictions;
        }
        combos_[k] = e.quantity;
        combo_order_.push_back(k);
      }
    }
    if (!e.increment_known)
      ++unknown_gifts;
    else if (UINT64_MAX - verified_gift_delta >= e.increment)
      verified_gift_delta += e.increment;
    else {
      e.increment_known = false;
      ++unknown_gifts;
    }
  } else if (e.type == "danmaku")
    ++danmaku;
  else if (e.type == "enter")
    ++enters;
  else if (e.type == "member")
    ++members;
  rows_.push_back(e);
  if (rows_.size() > 256) {
    rows_.pop_front();
    ++evicted_rows;
  }
  return true;
}
} // namespace live
