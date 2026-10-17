#pragma once
#include "protocol.h"
#include <cstdint>
#include <string>
#include <vector>
namespace live {
// Bounded, valid Unicode scalars; controls removed and broken UTF-8 replaced.
std::vector<uint32_t> screen_scalars(const std::string &text, size_t limit = 1024);
std::string screen_text(const std::string &text, size_t limit = 256);
std::vector<std::string> screen_wrap(const std::string &text, size_t columns = 28);
struct ScreenHistory {
  Event chat, activity;
  bool has_chat = false, has_activity = false;
  void accept(const Event &event);
};
struct ScreenInput {
  std::string state, reason, ssid, room_url, ip, ap_ssid, ap_password, audio_state, control_code;
  bool wifi = false, connected = false, storage = false, signer = false,
       restart = false, auto_reply = false, key_set = false;
  bool paused = false, volume_feedback = false;
  unsigned volume = 25;
  ScreenHistory history;
};
struct ScreenPage {
  std::string title, header = "火象直播助手";
  bool volume_feedback = false;
  unsigned volume = 0; // Clamped to the device safety limit, 0..70.
  std::vector<std::string> lines, footer;
  bool running = false;
};
ScreenPage screen_page(const ScreenInput &input, size_t page = 0);
}
