#include "screen.h"
#include "control.h"
#include <algorithm>
namespace live {
static std::string encode(uint32_t c) {
  std::string s;
  if (c < 0x80) s += char(c);
  else if (c < 0x800) { s += char(0xc0 | (c >> 6)); s += char(0x80 | (c & 63)); }
  else if (c < 0x10000) {
    s += char(0xe0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63));
  } else {
    s += char(0xf0 | (c >> 18)); s += char(0x80 | ((c >> 12) & 63));
    s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63));
  }
  return s;
}
std::vector<uint32_t> screen_scalars(const std::string &s, size_t limit) {
  std::vector<uint32_t> out;
  limit = std::min(limit, size_t(1024));
  for (size_t i = 0; i < s.size() && out.size() < limit;) {
    uint8_t b = s[i++]; uint32_t c = b; size_t n = 0; uint32_t low = 0;
    if (b < 0x80) { if (b >= 32 && b != 127) out.push_back(b); else if (b == '\n' || b == '\t') out.push_back(' '); continue; }
    if (b >= 0xc2 && b <= 0xdf) { n = 1; c = b & 31; low = 0x80; }
    else if (b >= 0xe0 && b <= 0xef) { n = 2; c = b & 15; low = 0x800; }
    else if (b >= 0xf0 && b <= 0xf4) { n = 3; c = b & 7; low = 0x10000; }
    else { out.push_back(0x25a1); continue; }
    bool valid = i + n <= s.size();
    for (size_t k = 0; valid && k < n; ++k) {
      uint8_t v = s[i+k]; if ((v & 0xc0) != 0x80) valid = false; else c = (c << 6) | (v & 63);
    }
    if (!valid) { out.push_back(0x25a1); continue; }
    i += n;
    if (c < low || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) c = 0x25a1;
    // Remove invisible direction/control/format characters, including bidi overrides.
    if ((c >= 0x80 && c <= 0x9f) || c == 0xfeff || (c >= 0x200b && c <= 0x200f) ||
        (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f)) continue;
    out.push_back(c);
  }
  return out;
}
std::string screen_text(const std::string &text, size_t limit) {
  std::string out; for (auto c : screen_scalars(text, limit)) out += encode(c); return out;
}
std::vector<std::string> screen_wrap(const std::string &text, size_t columns) {
  columns = std::max(size_t(2), std::min(columns, size_t(28)));
  std::vector<std::string> rows; std::string row; size_t used = 0;
  for (auto c : screen_scalars(text)) {
    size_t width = c < 0x80 ? 1 : 2;
    if (used + width > columns) { rows.push_back(row); row.clear(); used = 0; }
    row += encode(c); used += width;
  }
  if (!row.empty()) rows.push_back(row);
  if (rows.empty()) rows.push_back("");
  return rows;
}
void ScreenHistory::accept(const Event &e) {
  if (e.type == "reply_update") {
    if (has_chat && chat.room_id == e.room_id && chat.event_id == e.event_id) {
      chat.reply = screen_text(e.reply, 512); chat.reply_status = e.reply_status;
    }
    return;
  }
  if (e.type != "danmaku" && e.type != "enter" && e.type != "gift") return;
  Event bounded;
  bounded.type = e.type; bounded.room_id = e.room_id;
  bounded.event_id = e.event_id; bounded.nickname = screen_text(e.nickname, 64);
  bounded.user_id = screen_text(e.user_id, 64); bounded.content = screen_text(e.content, 512);
  bounded.gift_name = screen_text(e.gift_name, 64); bounded.gift_id = screen_text(e.gift_id, 64);
  bounded.quantity_known = e.quantity_known; bounded.quantity = e.quantity;
  bounded.reply = screen_text(e.reply, 512); bounded.reply_status = e.reply_status;
  if (e.type == "danmaku") { chat = bounded; has_chat = true; }
  else { activity = bounded; has_activity = true; }
}
static std::string audio_label(const std::string &s) {
  if (s == "local_test_transport_done") return "音频：本地语音测试完成";
  if (s == "local_tts_unavailable") return "音频：请安装本地语音包";
  if (s == "test_tone") return "扬声器：正在播放测试音";
  if (s == "test_transport_done") return "测试音传输完成 / 请确认听感";
  if (s == "audio_synthesizing") return "音频：正在合成语音";
  if (s == "audio_playing") return "音频：正在播放";
  if (s == "audio_transport_done") return "音频：传输完成";
  if (s == "audio_cancelled") return "音频：已停止";
  if (s == "audio_muted") return "音频：已静音";
  if (s == "tts_failed") return "音频：合成失败";
  if (s == "audio_failed" || s == "driver_failed" || s == "task_failed") return "音频：驱动或播放失败";
  if (s == "audio_not_ready" || s == "audio_unavailable" || s == "unsupported_board") return "音频：未就绪";
  if (s == "audio_skipped_busy") return "音频：忙碌，已跳过";
  return "中键暂停 / 长按三秒关机";
}
static void page_lines(std::vector<std::string> &out, const std::string &text, size_t count, size_t page) {
  auto rows = screen_wrap(text);
  size_t pages = (rows.size() + count - 1) / count;
  size_t offset = (page % pages) * count;
  for (size_t i = 0; i < count; ++i) out.push_back(offset + i < rows.size() ? rows[offset+i] : "");
}
ScreenPage screen_page(const ScreenInput &s, size_t page) {
  ScreenPage p;
  p.volume_feedback = s.volume_feedback;
  p.volume = std::min(s.volume, 70u);
  if (p.volume_feedback)
    p.header = std::string(p.volume == 0 ? "静音 " : p.volume == 70 ? "上限 " : "音量 ") +
      std::to_string(p.volume) + "%";
  auto detail = [&](const std::string &text) { page_lines(p.lines, text, 1, page); };
  if (s.wifi && control_lan_ip(s.ip) && s.control_code == CONTROL_PASSWORD) {
    p.footer = {std::string("用户") + CONTROL_USER + " 码:" + s.control_code, "http://" + s.ip};
  } else {
    p.footer = {s.wifi ? "局域网不可用 / 用热点" : "连接盒子热点打开控制页", "http://192.168.4.1"};
  }
  bool provisioning = false;
  if (s.paused) {
    p.title = "已暂停";
    detail("AI与语音暂停，事件继续记录");
  } else if (s.state == "unsupported_board") { p.title = "硬件资源不足"; detail("此固件需要S3 / 16MB闪存 / 8MB PSRAM"); }
  else if (s.state == "starting") { p.title = "正在启动"; detail("正在初始化屏幕、记录与网络"); }
  else if (!s.storage) { p.title = "记录存储异常"; detail("采集已停止，保留原有数据"); }
  else if (s.restart) { p.title = "配置已保存"; detail("请在配置页点击重启设备，新配置尚未生效"); provisioning = true; }
  else if (!s.wifi) {
    p.title = s.ssid.empty() ? "待配网" : "正在连接网络";
    detail(s.ssid.empty() ? "手机连接下方热点，再打开配置页" : "Wi-Fi未连接，请检查配置或网络"); provisioning = true;
  } else if (s.room_url.empty()) { p.title = "待设置直播间"; detail("请在配置页填写直播间地址，保存后重启"); provisioning = true; }
  else if (s.state == "waiting_time") { p.title = "等待网络校时"; detail("尚未建立直播连接，请检查网络"); }
  else if (s.state == "invalid_room") { p.title = "直播地址无效"; detail("请修改直播间地址，保存后重启"); provisioning = true; }
  else if (s.state == "resolve_failed") { p.title = "直播间解析失败"; detail("可能未开播、网络异常或平台限制；正在重试"); }
  else if (s.state == "resolving") { p.title = "正在解析直播间"; detail("尚未收到直播事件"); }
  else if (s.state == "sign_failed") { p.title = "签名自检失败"; detail("原生签名计算失败，30秒后重试"); }
  else if (s.state == "blocked_native_signer" || !s.signer) { p.title = "采集尚未打通"; detail("设备原生签名不可用，尚未连接真实直播"); }
  else if (s.state == "signing") { p.title = "正在生成签名"; detail("本板原生计算，不使用电脑或云签名"); }
  else if (s.state == "connecting") { p.title = "正在连接直播"; detail("正在进行TLS握手，尚未确认直播事件"); }
  else if (s.state == "disconnected") { p.title = "直播连接断开"; detail("未采集中，15秒后重新解析并连接"); }
  else if (s.state == "connection_timeout") { p.title = "直播连接超时"; detail("未收到握手成功，15秒后重试"); }
  else if (s.state == "task_failed" || s.state == "transport_failed") { p.title = "采集连接异常"; detail("请检查配置并重启设备"); }
  else if (s.connected && s.state == "connected_unverified") { p.title = "运行中"; p.running = true;  }
  else { p.title = "等待直播连接"; detail("未连接，不代表正在采集"); }
  if (provisioning) {
    p.lines.push_back("配置热点："); page_lines(p.lines, s.ap_ssid.empty() ? "热点正在启动" : s.ap_ssid, 1, 0);
    p.lines.push_back("热点密码："); page_lines(p.lines, s.ap_password.empty() ? "等待热点就绪" : s.ap_password, 1, 0);
    p.lines.push_back("配置页 192.168.4.1");
    p.lines.push_back(s.wifi ? "外网Wi-Fi：已连接" : "外网Wi-Fi：未连接");
    p.lines.push_back(s.room_url.empty() ? "直播间：未设置" : "直播间：已设置");
    p.lines.push_back(audio_label(s.audio_state));
    return p;
  }
  const auto &h = s.history;
  std::string activity = "进场 / 礼物：暂无记录";
  if (h.has_activity) {
    auto &e = h.activity;
    activity = (e.type == "enter" ? "进场：" : "礼物：") + (e.nickname.empty() ? "访客" : e.nickname);
    if (e.type == "gift") activity += " " + (e.gift_name.empty() ? "礼物ID:" + e.gift_id : e.gift_name) +
      (e.quantity_known ? " x" + std::to_string(e.quantity) : " 数量未知");
  }
  page_lines(p.lines, activity, 1, page);
  page_lines(p.lines, h.has_chat ? "弹幕：" + (h.chat.nickname.empty() ? "访客" : h.chat.nickname) : "弹幕：暂无真实记录", 1, page);
  page_lines(p.lines, h.has_chat ? "ID:" + h.chat.user_id : "等待真实事件", 1, page);
  page_lines(p.lines, h.has_chat ? h.chat.content : "", 2, page);
  std::string rs = h.chat.reply_status;
  std::string label = "回复：暂无";
  if (rs == "requesting") label = "回复：正在生成";
  else if (rs == "text_ready_no_audio") label = "回复文字 / 未播放";
  else if (rs == "local_tts_unavailable") label = "回复：请安装本地语音包";
  else if (rs == "audio_synthesizing") label = "回复：正在合成语音";
  else if (rs == "audio_playing") label = "回复：正在播放";
  else if (rs == "audio_transport_done") label = "回复：音频传输完成";
  else if (rs == "audio_cancelled") label = "回复：播报已停止";
  else if (rs == "audio_muted") label = "回复：已静音";
  else if (rs == "audio_skipped_busy") label = "回复：播报忙，已跳过";
  else if (rs == "tts_failed") label = "回复：语音合成失败";
  else if (rs == "audio_failed" || rs == "audio_unavailable" || rs == "audio_not_ready") label = "回复：音频未就绪";
  else if (rs == "failed") label = "回复：生成失败";
  else if (rs == "skipped_busy") label = "回复：队列忙，已跳过";
  else if (rs == "disabled") label = "回复：未启用或未就绪";
  else if (!s.auto_reply || !s.key_set) label = "回复：未开启或未设密钥";
  p.lines.push_back(label); page_lines(p.lines, h.has_chat ? h.chat.reply : "", 2, page);
  return p;
}
}
