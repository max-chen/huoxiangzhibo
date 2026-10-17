#pragma once
#include <cstdint>
namespace live {
enum class KeyAction { none, click, repeat, shutdown };
// Active-low physical input sampled at 10ms. Ignore any button held at startup.
class Key {
  bool armed_ = false, raw_ = false, down_ = false, long_ = false;
  uint64_t changed_ = 0, pressed_ = 0, repeat_ = 0;
public:
  bool down() const { return down_; } // Debounced, armed input; startup-held is never down.
  KeyAction tick(bool pressed, uint64_t now, bool middle) {
    if (pressed != raw_) { raw_ = pressed; changed_ = now; }
    if (now - changed_ < 40) return KeyAction::none;
    if (!armed_) { if (!raw_) armed_ = true; return KeyAction::none; }
    if (raw_ != down_) {
      down_ = raw_;
      if (down_) { pressed_ = now; repeat_ = now + 500; long_ = false;
        return middle ? KeyAction::none : KeyAction::click; }
      if (middle && !long_) return KeyAction::click;
    }
    if (down_ && middle && !long_ && now - pressed_ >= 3000) {
      long_ = true; return KeyAction::shutdown;
    }
    if (down_ && !middle && now >= repeat_) {
      repeat_ = now + 180; return KeyAction::repeat;
    }
    return KeyAction::none;
  }
};
// UI-only, monotonic milliseconds. Holds never expire (including at 0/70).
// Timing starts on the last debounced release, not the last volume change.
class VolumeHud {
  bool held_ = false, touched_ = false;
  uint64_t released_ = 0;
public:
  static constexpr uint64_t linger_ms = 1200;
  void update(bool held, uint64_t now) {
    if (held) touched_ = true;
    if (held_ && !held) released_ = now;
    held_ = held;
  }
  bool visible(uint64_t now) const {
    return touched_ && (held_ || (now >= released_ && now - released_ < linger_ms));
  }
};
inline unsigned volume_step(unsigned volume, int delta) {
  int v = static_cast<int>(volume) + delta;
  return static_cast<unsigned>(v < 0 ? 0 : v > 70 ? 70 : v);
}
}
