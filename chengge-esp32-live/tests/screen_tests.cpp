#include "screen.h"
#include "provisioning.h"
#include <iostream>
#include <stdexcept>
using namespace live;
static unsigned assertions;
#define CHECK(x) do { ++assertions; if (!(x)) throw std::runtime_error(#x); } while (0)
static bool contains(const ScreenPage &p, const std::string &text) {
  if (p.title.find(text) != std::string::npos) return true;
  for (auto &line : p.lines) if (line.find(text) != std::string::npos) return true;
  return false;
}
int main() {
  ScreenInput s; s.state = "starting";
  CHECK(screen_page(s).title == "正在启动");
  s.state = "waiting_wifi"; s.storage = true; s.ap_ssid = "ChengGe-TEST"; s.ap_password = kProvisioningPassword;
  auto p = screen_page(s);
  CHECK(p.title == "待配网"); CHECK(contains(p, s.ap_ssid)); CHECK(contains(p,s.ap_password));
  CHECK(contains(p,"192.168.4.1")); CHECK(!p.running);
  s.audio_state="test_tone"; CHECK(contains(screen_page(s),"正在播放测试音"));
  s.audio_state="test_transport_done"; CHECK(contains(screen_page(s),"请确认听感"));
  s.audio_state="audio_muted"; CHECK(contains(screen_page(s),"已静音"));
  s.ssid = "network"; CHECK(screen_page(s).title == "正在连接网络");
  s.wifi = true; s.connected = true;
  CHECK(screen_page(s).title == "待设置直播间"); CHECK(!screen_page(s).running);
  s.room_url = "https://live.douyin.com/123"; s.state = "blocked_native_signer";
  CHECK(screen_page(s).title == "采集尚未打通"); CHECK(!screen_page(s).running);
  s.signer = true; CHECK(!screen_page(s).running);
  s.state = "signing"; CHECK(screen_page(s).title == "正在生成签名"); CHECK(!screen_page(s).running);
  s.state = "connecting"; CHECK(screen_page(s).title == "正在连接直播"); CHECK(!screen_page(s).running);
  s.state = "disconnected"; CHECK(screen_page(s).title == "直播连接断开"); CHECK(!screen_page(s).running);
  CHECK(contains(screen_page(s), "未采集中"));
  s.state = "connection_timeout"; CHECK(screen_page(s).title == "直播连接超时"); CHECK(!screen_page(s).running);
  s.state = "sign_failed"; CHECK(screen_page(s).title == "签名自检失败"); CHECK(!screen_page(s).running);
  s.state = "connected_unverified"; CHECK(screen_page(s).running);
  s.storage = false; CHECK(!screen_page(s).running); CHECK(screen_page(s).title == "记录存储异常");
  s.storage = true; s.restart = true; CHECK(screen_page(s).title == "配置已保存"); CHECK(!screen_page(s).running);
  s.restart = false;
  for (const char *st : {"waiting_time", "invalid_room", "resolve_failed", "resolving", "task_failed", "transport_failed", "unsupported_board"}) {
    s.state = st; CHECK(!screen_page(s).running);
  }
  s.state = "waiting_connection"; s.connected = false; CHECK(!screen_page(s).running);
  s.connected = true; CHECK(!screen_page(s).running);
  s.state = "unknown_state"; CHECK(!screen_page(s).running);
  s.state = "signing"; CHECK(screen_page(s).title == "正在生成签名"); CHECK(!screen_page(s).running);
  s.state = "connecting"; CHECK(screen_page(s).title == "正在连接直播"); CHECK(!screen_page(s).running);
  s.state = "sign_failed"; CHECK(screen_page(s).title == "签名自检失败"); CHECK(!screen_page(s).running);
  s.state = "connected_unverified"; CHECK(screen_page(s).running);
  Event e; e.type = "danmaku"; e.room_id = "room"; e.event_id = "first";
  e.nickname = "张三"; e.user_id = "12345"; e.content = "这个商品多少钱？";
  s.history.accept(e); p = screen_page(s); CHECK(contains(p,"张三")); CHECK(contains(p,"12345")); CHECK(contains(p,"多少钱"));
  Event r; r.type = "reply_update"; r.room_id = e.room_id; r.event_id = "wrong";
  r.reply = "测试文字回复"; r.reply_status = "text_ready_no_audio";
  s.history.accept(r); CHECK(s.history.chat.reply.empty());
  r.event_id = e.event_id; r.room_id = "wrong"; s.history.accept(r); CHECK(s.history.chat.reply.empty());
  r.room_id = e.room_id; s.history.accept(r); CHECK(s.history.chat.reply == r.reply);
  CHECK(contains(screen_page(s),"未播放")); CHECK(contains(screen_page(s),r.reply));
  for (const auto &st : {"audio_synthesizing", "audio_playing", "audio_transport_done", "audio_cancelled", "audio_muted", "audio_skipped_busy", "tts_failed", "audio_failed", "audio_unavailable", "audio_not_ready"}) {
    r.reply_status=st; s.history.accept(r); CHECK(!contains(screen_page(s),"回复：暂无"));
    CHECK(screen_page(s).lines.size() <= 9);
  }
  r.reply_status="text_ready_no_audio"; s.history.accept(r);
  Event a; a.type = "enter"; a.nickname = "李四"; s.history.accept(a);
  CHECK(contains(screen_page(s), "进场：李四")); CHECK(s.history.chat.nickname == "张三");
  a.type = "member"; a.nickname = "NOT_ENTRY"; s.history.accept(a); CHECK(s.history.activity.nickname == "李四");
  a.type = "gift"; a.nickname = "王五"; a.gift_name = "玫瑰"; a.quantity_known = false;
  s.history.accept(a); CHECK(contains(screen_page(s,1),"数量未知"));
  a.quantity_known = true; a.quantity = 17; s.history.accept(a); CHECK(contains(screen_page(s),"x17"));
  e.event_id = "second"; e.nickname = "赵六"; s.history.accept(e); s.history.accept(r);
  CHECK(s.history.chat.reply.empty()); CHECK(s.history.chat.nickname == "赵六");
  CHECK(screen_text(std::string("A\0B\x1b",4)) == "AB");
  CHECK(screen_text("你好\nworld\t!") == "你好 world !");
  CHECK(screen_text("a\xe2\x80\xae" "b") == "ab");
  for (auto text : {std::string("\xff"),std::string("\xc0\xaf"),std::string("\xed\xa0\x80"),std::string("\xf4\x90\x80\x80"),std::string("\xe4\xb8")}) {
    auto normalized = screen_text(text); CHECK(!normalized.empty()); CHECK(screen_text(normalized) == normalized);
  }
  auto rows = screen_wrap("你好你好你好",4); CHECK(rows.size() == 3); CHECK(rows[0] == "你好");
  rows = screen_wrap("abc你好",4); CHECK(rows.size() == 2); CHECK(rows[0] == "abc"); CHECK(rows[1] == "你好");
  CHECK(screen_scalars(std::string(10000,'a')).size() == 1024);
  CHECK(screen_scalars("ABCDE",3).size() == 3);
  CHECK(screen_wrap("",0).size() == 1);
  for (auto status : {"requesting","failed","disabled","skipped_busy","text_ready_no_audio"}) {
    r.event_id = e.event_id; r.reply_status = status; s.history.accept(r);
    CHECK(contains(screen_page(s), status == std::string("requesting") ? "正在生成" :
      status == std::string("failed") ? "生成失败" : status == std::string("disabled") ? "未启用" :
      status == std::string("skipped_busy") ? "已跳过" : "未播放"));
  }
  e.content.clear(); for (int i = 0; i < 150; ++i) e.content += "长弹幕";
  s.history.accept(e); auto p0 = screen_page(s,0), p1 = screen_page(s,1);
  CHECK(p0.lines.size() <= 9); CHECK(p1.lines.size() <= 9);
  for (size_t page = 0; page < 100; ++page) {
    auto view = screen_page(s,page); CHECK(view.lines.size() <= 9);
    for (auto &line : view.lines) {
      size_t cols = 0; for (auto c : screen_scalars(line)) cols += c < 128 ? 1 : 2;
      CHECK(cols <= 28); CHECK(screen_text(line) == line);
    }
  }
  s.wifi = true; s.ip = "192.168.1.88"; s.control_code = "123456";
  CHECK(!contains(screen_page(s), "采集完整性未验收"));
  s.paused = true; s.volume = 35;
  CHECK(screen_page(s).title == "已暂停");
  CHECK(screen_page(s).lines.size() <= 9);
  CHECK(contains(screen_page(s), "继续记录"));
  s.paused = false;
  CHECK(screen_page(s).title == "运行中");
  CHECK(screen_page(s).header == "火象直播助手");
  auto stable_page = screen_page(s);
  s.volume = 70; CHECK(screen_page(s).header == stable_page.header);
  CHECK(screen_page(s).title == stable_page.title); // API changes/boot do not open HUD.
  s.volume_feedback = true;
  for (unsigned volume : {0u, 5u, 25u, 65u, 70u, 100u, 999u}) {
    s.volume = volume; auto hud_page = screen_page(s);
    CHECK(hud_page.volume_feedback && hud_page.volume <= 70);
    CHECK(hud_page.lines == stable_page.lines && hud_page.footer == stable_page.footer);
    CHECK(hud_page.title == stable_page.title);
    CHECK(hud_page.header == std::string(volume == 0 ? "静音 " : volume >= 70 ? "上限 " : "音量 ") +
      std::to_string(std::min(volume,70u)) + "%");
    unsigned columns=0; for (auto c : screen_scalars(hud_page.header)) columns += c < 128 ? 1 : 2;
    CHECK(columns*8 <= 72); // x8..80, before the bar at x88.
    CHECK((hud_page.volume*88+35)/70 <= 88);
  }
  for (auto state : {"starting", "waiting_wifi", "connected_unverified", "connecting", "disconnected", "invalid_room"}) {
    s.state=state;
    for (bool paused : {false,true}) {
      s.paused=paused; s.volume_feedback=false; auto normal=screen_page(s);
      s.volume_feedback=true; auto overlay=screen_page(s);
      CHECK(normal.title == overlay.title && normal.lines == overlay.lines && normal.footer == overlay.footer);
      CHECK(normal.lines.size() <= 9 && overlay.lines.size() <= 9);
    }
  }
  s.state="connected_unverified"; s.volume_feedback=false; s.paused=true;
  r.reply="暂停仍显示回复"; r.reply_status="audio_cancelled"; s.history.accept(r);
  CHECK(contains(screen_page(s),r.reply)); CHECK(screen_page(s).lines.size() == 9);
  s.paused=false;
  auto expected_footer = screen_page(s).footer;
  CHECK(expected_footer.size() == 2);
  CHECK(expected_footer[0] == "用户admin 码:123456");
  CHECK(expected_footer[1] == "http://192.168.1.88");
  for (auto state : {"starting", "waiting_wifi", "connected_unverified", "connecting", "disconnected", "invalid_room"}) {
    s.state = state;
    for (size_t page = 0; page < 20; ++page) {
      auto view = screen_page(s, page);
      CHECK(view.lines.size() <= 9); CHECK(view.footer == expected_footer);
      for (auto &line : view.footer) CHECK(screen_wrap(line).size() == 1);
    }
  }
  s.ip = "10.100.200.250"; CHECK(screen_page(s).footer[1] == "http://10.100.200.250");
  CHECK(screen_wrap(screen_page(s).footer[1]).size() == 1);
  for (const auto &ip : {"", "0.0.0.0", "8.8.8.8", "192.168.4.1", "192.168.01.1", "10.1.2.999", "10.1.2.3/x", "172.15.1.1", "172.32.0.1"}) {
    s.ip = ip; CHECK(screen_page(s).footer[1] == "http://192.168.4.1");
    for (auto &line : screen_page(s).footer) CHECK(screen_wrap(line).size() == 1);
  }
  s.ip = "192.168.1.88"; s.wifi = false;
  CHECK(screen_page(s).footer[1] == "http://192.168.4.1");
  CHECK(screen_page(s).footer[0].find(s.control_code) == std::string::npos);
  s.wifi = true; s.control_code = "invalid";
  CHECK(screen_page(s).footer[1] == "http://192.168.4.1");
  std::cout << "PASS screen: " << assertions << " assertions (state, UTF-8, real event identity, replies, gifts, pagination)\n";
}
