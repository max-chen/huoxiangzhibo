#include "voice.h"
#include "control.h"
#include "config.h"
#include "provisioning.h"
#include "audio.h"
#include "journal.h"
#include "ledger.h"
#include "room.h"
#include <fstream>
#include <cstring>
#include <algorithm>
#include <functional>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using namespace live;
using V = std::vector<uint8_t>;
static unsigned assertions = 0, cases = 0;
static std::string fixtures, scratch;
#define CHECK(x)                                                                                   \
  do {                                                                                             \
    ++assertions;                                                                                  \
    if (!(x))                                                                                      \
      throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #x);   \
  } while (0)
static Bytes view(const V &b) { return {b.data(), b.size()}; }
static Bytes view(const std::string &b) {
  return {reinterpret_cast<const uint8_t *>(b.data()), b.size()};
}
static void reject(const std::function<void()> &f) {
  bool thrown = false;
  try {
    f();
  } catch (const std::runtime_error &) {
    thrown = true;
  }
  CHECK(thrown);
}
static void test(const char *name, const std::function<void()> &f) {
  f();
  ++cases;
  std::cout << "PASS " << name << '\n';
}
static V read(const std::string &path) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    throw std::runtime_error("missing fixture: " + path);
  return V(std::istreambuf_iterator<char>(f), {});
}
static void write(const std::string &path, const std::string &s) {
  std::ofstream f(path, std::ios::binary);
  f.write(s.data(), s.size());
}
static void var(V &b, uint64_t n) {
  do {
    b.push_back(uint8_t(n & 127) | (n >= 128 ? 128 : 0));
    n >>= 7;
  } while (n);
}
static V n(unsigned tag, uint64_t value) {
  V b;
  var(b, uint64_t(tag) << 3);
  var(b, value);
  return b;
}
static V s(unsigned tag, const V &v) {
  V b;
  var(b, (uint64_t(tag) << 3) | 2);
  var(b, v.size());
  b.insert(b.end(), v.begin(), v.end());
  return b;
}
static V t(unsigned tag, const std::string &v) { return s(tag, V(v.begin(), v.end())); }
static V join(std::initializer_list<V> fields) {
  V b;
  for (auto &v : fields)
    b.insert(b.end(), v.begin(), v.end());
  return b;
}
static Event decode(const std::string &method, const V &b, uint64_t id = 0,
                    const std::string &room = "123456") {
  return decode_event(method, view(b), id, room);
}
static Event gift(unsigned event, uint64_t quantity, const std::string &mode = "cumulative") {
  Event e;
  e.type = "gift";
  e.event_id = std::to_string(event);
  e.room_id = "123456";
  e.user_id = "77";
  e.recipient_id = "88";
  e.gift_id = "99";
  e.group_id = "555";
  e.quantity = quantity;
  e.quantity_known = true;
  e.quantity_mode = mode;
  return e;
}
int main(int argc, char **argv) {


  try {
    if (argc != 3)
      return 2;
    fixtures = argv[1];
    scratch = argv[2];
    test("local voice fallback, rate and control credentials", [] { live::Config c; CHECK(!live::cloud_voice(c));
    c.tts_enabled=true; CHECK(!live::cloud_voice(c));
    c.tts_key="test-key"; CHECK(live::cloud_voice(c));
    c.tts_provider="azure"; c.tts_region=""; CHECK(!live::cloud_voice(c));
    c.tts_region="eastasia"; CHECK(live::cloud_voice(c));
    c.tts_enabled=false; CHECK(!live::cloud_voice(c));
    CHECK(live::local_voice_speed(0)==3 && live::local_voice_speed(100)==3);
    CHECK(live::local_voice_speed(120)==4 && live::local_voice_speed(125)==4);
    CHECK(live::local_voice_speed(150)==5 && live::local_voice_speed(999)==5);
    CHECK(std::string(live::CONTROL_USER)=="admin" && std::string(live::CONTROL_PASSWORD)=="123456");
    });
    test("shared hotspot default and old-password migration", [] {
      CHECK(std::string(kProvisioningPassword) == "123456789");
      CHECK(needs_provisioning_password_update(""));
      CHECK(needs_provisioning_password_update("0123456789abcdef"));
      CHECK(needs_provisioning_password_update("different-password"));
      CHECK(!needs_provisioning_password_update("123456789"));
    });
    test("protobuf uint64 and decimal-string IDs", [] {
      auto b = join({n(1, UINT64_MAX), t(2, "9007199254740993"), n(3, 1), n(3, 2)});
      Proto p(view(b));
      CHECK(p.number(1) == UINT64_MAX);
      CHECK(p.number(2) == 9007199254740993ULL);
      CHECK(p.number(3) == 2);
      CHECK(p.number(4, 7) == 7);
      CHECK(id(0).empty());
      CHECK(id(UINT64_MAX) == "18446744073709551615");
    });
    test("protobuf malformed wire, lengths and overflow", [] {
      for (V b : {V{0}, V{0x80}, V{0x0b}, V{0x0d, 0}, V{0x09, 0}, V{0x0a, 2, 1},
                  V{0x08, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 2}})
        reject([&] { Proto p(view(b)); });
      auto b = t(1, "18446744073709551616");
      reject([&] { Proto(view(b)).number(1); });
      b = t(1, "12x");
      reject([&] { Proto(view(b)).number(1); });
      b = n(1, 1);
      reject([&] { Proto(view(b)).bytes(1); });
      b.assign(MAX_EXPANDED + 1, 0);
      reject([&] { Proto p(view(b)); });
      b.clear();
      for (unsigned i = 0; i < 16385; ++i) {
        b.push_back(8);
        b.push_back(0);
      }
      reject([&] { Proto p(view(b)); });
    });
    test("UTF8 strict validation and codepoint-safe truncation", [] {
      CHECK(valid_utf8(view(std::string("火象🎁"))));
      CHECK(valid_utf8({nullptr, 0}));
      for (V b : {V{0}, V{0xc0, 0xaf}, V{0xed, 0xa0, 0x80}, V{0xf4, 0x90, 0x80, 0x80},
                  V{0xe4, 0xbd}, V{0x80}})
        CHECK(!valid_utf8(view(b)));
      auto b = t(1, "a火象");
      bool clipped = false;
      CHECK(Proto(view(b)).text(1, 3, &clipped) == "a");
      CHECK(clipped);
      CHECK(Proto(view(b)).text(1, 4) == "a成");
      b = s(1, V{0});
      reject([&] { Proto(view(b)).text(1); });
    });
    test("chat metadata and room isolation", [] {
      auto common = join({n(2, 9007199254740993ULL), n(3, 123456), n(4, 1791655200)});
      auto b = join({s(1, common), s(2, join({n(1, UINT64_MAX), t(3, "观众")})), t(3, "价格？")});
      auto e = decode("WebcastChatMessage", b);
      CHECK(e.type == "danmaku" && e.content == "价格？" && e.nickname == "观众");
      CHECK(e.user_id == "18446744073709551615" && e.event_id == "9007199254740993");
      CHECK(e.platform_time == 1791655200);
      CHECK(decode("WebcastChatMessage", b, 42).event_id == "42");
      reject([&] { decode("WebcastChatMessage", b, 0, "other"); });
      e = decode("WebcastChatMessage", t(3, "匿名"));
      CHECK(e.room_id == "123456" && e.nickname == "观众" && e.user_id.empty());
    });
    test("member action is authoritative; absent action is conservative", [] {
      CHECK(decode("WebcastMemberMessage", n(10, 1)).type == "enter");
      CHECK(decode("WebcastMemberMessage", join({n(10, 2), t(11, "进入直播间")})).type == "member");
      CHECK(decode("WebcastMemberMessage", t(11, "进入直播间")).type == "enter");
      CHECK(decode("WebcastMemberMessage", t(11, "entered the room")).type == "enter");
      CHECK(decode("WebcastMemberMessage", t(11, "礼物来了")).type == "member");
      CHECK(decode("WebcastMemberMessage", n(12, UINT64_MAX)).user_id == "18446744073709551615");
    });
    test("gift fields and quantity ambiguity", [] {
      auto g = join({n(5, 99), n(10, 1), n(12, 10), t(16, "合成礼物")});
      auto b = join({s(7, n(1, 77)), s(8, n(1, 88)), s(15, g), n(5, 3), n(11, 555), n(9, 1)});
      auto e = decode("WebcastGiftMessage", b);
      CHECK(e.type == "gift" && e.user_id == "77" && e.recipient_id == "88");
      CHECK(e.gift_id == "99" && e.gift_name == "合成礼物" && e.repeat_end);
      CHECK(e.quantity == 3 && e.quantity_known && e.quantity_mode == "cumulative");
      CHECK(e.unit_known && e.unit_diamonds == 10);
      CHECK(decode("WebcastGiftMessage", join({b, n(4, 2)})).quantity_mode == "unknown");
      CHECK(decode("WebcastGiftMessage", join({s(15, n(10, 0)), n(5, 2)})).quantity_mode ==
            "increment");
      CHECK(!decode("WebcastGiftMessage", {}).quantity_known);
      reject([&] { decode("WebcastGiftMessage", n(9, 2)); });
    });
    test("ledger gift combo first observation, end and regression", [] {
      Ledger l;
      auto a = gift(1, 1);
      CHECK(l.accept(a));
      CHECK(!a.increment_known);
      auto b = gift(2, 3);
      CHECK(l.accept(b));
      CHECK(b.increment_known && b.increment == 2);
      auto c = gift(3, 3);
      c.repeat_end = true;
      CHECK(l.accept(c));
      CHECK(c.increment_known && c.increment == 0);
      auto d = gift(4, 2);
      CHECK(l.accept(d));
      CHECK(d.increment_known && d.increment == 0);
      CHECK(l.gifts == 4 && l.unknown_gifts == 1 && l.verified_gift_delta == 2);
      CHECK(!l.accept(b));
      CHECK(l.duplicates == 1);
    });
    test("ledger room, sender and recipient combo isolation", [] {
      Ledger l;
      auto a = gift(1, 1);
      l.accept(a);
      auto b = gift(2, 8);
      b.recipient_id = "different";
      l.accept(b);
      CHECK(!b.increment_known);
      auto c = gift(3, 8);
      c.user_id = "different";
      l.accept(c);
      CHECK(!c.increment_known);
      auto d = gift(1, 8);
      d.room_id = "other";
      CHECK(l.accept(d));
      CHECK(!d.increment_known);
      auto e = gift(4, 2);
      l.accept(e);
      CHECK(e.increment == 1 && e.increment_known);
    });
    test("ledger missing identity, quantity and overflow are unknown", [] {
      Ledger l;
      auto a = gift(1, 3, "increment");
      a.user_id.clear();
      l.accept(a);
      CHECK(!a.increment_known);
      auto b = gift(2, 3, "increment");
      b.quantity_known = false;
      l.accept(b);
      CHECK(!b.increment_known);
      auto c = gift(3, 3, "increment");
      c.event_id.clear();
      l.accept(c);
      CHECK(!c.increment_known);
      auto d = gift(4, UINT64_MAX, "increment");
      l.accept(d);
      CHECK(d.increment_known);
      auto e = gift(5, 1, "increment");
      l.accept(e);
      CHECK(!e.increment_known);
      CHECK(l.verified_gift_delta == UINT64_MAX && l.unknown_gifts == 4);
    });
    test("ledger bounded retention, dedup and combo eviction", [] {
      Ledger l;
      for (unsigned i = 0; i < 1100; ++i) {
        auto e = gift(i, 1);
        e.group_id = std::to_string(i);
        CHECK(l.accept(e));
      }
      CHECK(l.rows().size() == 256 && l.evicted_rows == 844 && l.dedup_evictions == 76 &&
            l.combo_evictions == 972);
      auto e = gift(0, 2);
      e.group_id = "0";
      CHECK(l.accept(e));
      CHECK(!e.increment_known);
      l.update_reply("123456", "0", "回复", "text_ready_no_audio");
      CHECK(l.rows().back().reply == "回复");
      l.reset();
      CHECK(l.rows().empty() && l.gifts == 0);
    });
    test("diagnostic snapshot exact uint64 and bounded retained history", [] {
      Ledger ledger;
      ledger.danmaku = UINT64_MAX;
      ledger.gifts = 9007199254740993ULL;
      CHECK(ledger.counts().danmaku == UINT64_MAX);
      CHECK(ledger.counts().gifts == 9007199254740993ULL);
      ledger.reset();
      for (unsigned i = 0; i < 1500; ++i) {
        Event e; e.type = "enter"; e.room_id = "123456";
        e.event_id = std::to_string(i + 1);
        CHECK(ledger.accept(e));
      }
      auto c = ledger.counts();
      CHECK(c.enters == 1500);
      CHECK(c.retained_rows == 256);
      CHECK(c.evicted_rows == 1244);
      CHECK(c.dedup_evictions == 476);
      CHECK(c.danmaku == 0 && c.gifts == 0);
    });
    test("ledger entrances count events, not unique people", [] {
      Ledger l;
      Event e;
      e.room_id = "123456";
      e.user_id = "77";
      e.type = "enter";
      e.event_id = "1";
      l.accept(e);
      e.event_id = "2";
      l.accept(e);
      e.type = "member";
      l.accept(e);
      e.type = "danmaku";
      l.accept(e);
      CHECK(l.enters == 2 && l.members == 1 && l.danmaku == 1);
    });
    test("gzip normal, empty and optional headers", [] {
      auto b = read(fixtures + "/valid.gz");
      auto v = inflate_gzip(view(b));
      CHECK(v == V({'h', 'e', 'l', 'l', 'o', 0, 'w', 'o', 'r', 'l', 'd'}));
      b = read(fixtures + "/empty.gz");
      CHECK(inflate_gzip(view(b)).empty());
      b = read(fixtures + "/optional.gz");
      v = inflate_gzip(view(b));
      CHECK(std::string(v.begin(), v.end()) == "optional header");
    });
    test("gzip CRC, ISIZE, reserved flags, truncation and expansion rejection", [] {
      auto valid = read(fixtures + "/valid.gz");
      for (size_t offset : {size_t(0), size_t(3), valid.size() - 8, valid.size() - 4}) {
        auto b = valid;
        b[offset] ^= 0xff;
        reject([&] { inflate_gzip(view(b)); });
      }
      auto b = valid;
      b.resize(12);
      reject([&] { inflate_gzip(view(b)); });
      b = valid;
      b.push_back(0);
      reject([&] { inflate_gzip(view(b)); });
      b = join({valid, valid});
      reject([&] { inflate_gzip(view(b)); });
      b = read(fixtures + "/expansion.gz");
      reject([&] { inflate_gzip(view(b)); });
      b = read(fixtures + "/optional.gz");
      b[13] ^= 1;
      reject([&] { inflate_gzip(view(b)); });
    });
    test("synthetic packet chat/entry/gift, binary ACK and unsupported method", [] {
      auto b = read(fixtures + "/packet.pb");
      auto p = decode_packet(view(b), "123456");
      CHECK(p.log_id == 987 && p.need_ack && p.ack == std::string("ack\0binary", 10));
      CHECK(p.events.size() == 3 && p.unsupported == 1);
      CHECK(p.events[0].type == "danmaku" && p.events[1].type == "enter" &&
            p.events[2].type == "gift");
      auto ack = push_frame("ack", p.ack, p.log_id);
      Proto parsed(view(ack));
      CHECK(parsed.number(2) == 987 && parsed.text(7) == "ack");
      CHECK(parsed.bytes(8).n == 10);
      reject([&] { decode_packet(view(b), "other"); });
      b = s(8, read(fixtures + "/response.pb"));
      reject([&] { decode_packet(view(b), "123456"); });
      b.assign(MAX_WIRE + 1, 0);
      reject([&] { decode_packet(view(b), "123456"); });
    });
    test("room URL exact allowlist", [] {
      CHECK(parse_link("914173373284") == "914173373284");
      CHECK(parse_link("https://live.douyin.com/914173373284?anchor_id=1#test") == "914173373284");
      for (const std::string &u : {"", "http://live.douyin.com/1", "https://live.douyin.com.evil/1",
                                   "https://live.douyin.com@evil/1", "https://live.douyin.com/1/",
                                   "https://127.0.0.1/1", "123456789012345678901"})
        reject([&] { parse_link(u); });
    });
    test("room scanner chunk boundaries and recommendations", [] {
      std::string raw =
          R"(xxx {\"roomId\":\"999\",\"web_rid\":\"other\"} {\"roomId\":\"123456\",\"web_rid\":\"914173373284\"} {\"user_unique_id\":\"777\"})";
      for (size_t stride : {size_t(1), size_t(2), size_t(7), raw.size()}) {
        RoomScanner scan("914173373284");
        for (size_t i = 0; i < raw.size(); i += stride)
          scan.feed(raw.data() + i, std::min(stride, raw.size() - i));
        CHECK(scan.result().room_id == "123456" && scan.result().visitor_id == "777");
      }
      RoomScanner spaced("1");
      raw = "{\"roomId\": \"123\", \n\"web_rid\": \"1\"}";
      spaced.feed(raw.data(), raw.size());
      CHECK(spaced.result().room_id == "123");
    });
    test("room scanner refuses cross-object and conflicting mappings", [] {
      for (std::string raw : {R"({"roomId":"999"},{"web_rid":"1"})",
                              R"({"roomId":"999","irrelevant":1,"web_rid":"1"})",
                              R"({"roomId":"123","web_rid":"1"},{"roomId":"456","web_rid":"1"})"}) {
        RoomScanner scan("1");
        scan.feed(raw.data(), raw.size());
        CHECK(scan.result().room_id.empty());
      }
    });
    test("config binary roundtrip with full 16KB product information", [] {
      Config c;
      c.ssid = "火象WiFi";
      c.wifi_password = "12345678";
      c.room_url = "914173373284";
      c.deepseek_key = "synthetic-test-key-not-a-real-secret";
      c.auto_reply = true;
      c.products.assign(16384, '\n');
      auto b = encode_config(c);
      CHECK(b.size() < 20000);
      auto d = decode_config(view(b));
      CHECK(d.ssid == c.ssid && d.wifi_password == c.wifi_password && d.products == c.products &&
            d.auto_reply);
      CHECK(d.deepseek_key == c.deepseek_key && d.room_url == c.room_url);
      auto empty = encode_config(Config{});
      CHECK(empty.size() > 25 && empty[3] == '3' && !decode_config(view(empty)).auto_reply);
    });
    test("config schema, length, NUL, URL and truncation rejection", [] {
      auto b = encode_config(Config{});
      for (size_t i : {size_t(0), size_t(4), size_t(5)}) {
        auto v = b;
        v[i] = 0xff;
        reject([&] { decode_config(view(v)); });
      }
      auto v = b;
      v.push_back(0);
      reject([&] { decode_config(view(v)); });
      for (size_t len = 0; len < b.size(); ++len)
        reject([&] { decode_config({b.data(), len}); });
      Config c;
      c.products.assign(16385, 'x');
      reject([&] { encode_config(c); });
      c = {};
      c.products = std::string("a\0b", 3);
      reject([&] { encode_config(c); });
      c = {};
      c.wifi_password = "short";
      reject([&] { encode_config(c); });
      c = {};
      c.ssid.assign(33, 'x');
      reject([&] { encode_config(c); });
      c = {};
      c.deepseek_key = "bad\nkey";
      reject([&] { encode_config(c); });
      c = {};
      c.room_url = "https://evil/1";
      reject([&] { encode_config(c); });
    });
    test("audio config migration and explicit cost opt-in", [] {
      V legacy(25, 0); legacy[0]='C'; legacy[1]='G'; legacy[2]='L'; legacy[3]='1';
      auto old = decode_config(view(legacy));
      CHECK(!old.tts_enabled && old.volume == 25 && old.speech_rate == 120);
      CHECK(old.tts_voice == "zh-CN-YunxiNeural" && old.tts_key.empty());
      // A non-empty CGL1 fixture built independently of the CGL2 encoder.
      V populated{'C', 'G', 'L', '1', 1};
      for (const std::string &field : {std::string("test-network"), std::string("test-pass-123"),
            std::string("https://live.douyin.com/914173373284"), std::string("unit-test-key"),
            std::string("火象商品资料")}) {
        for (unsigned i = 0; i < 4; ++i) populated.push_back(uint8_t(field.size() >> (8*i)));
        populated.insert(populated.end(), field.begin(), field.end());
      }
      old = decode_config(view(populated));
      CHECK(old.auto_reply && old.ssid == "test-network" && old.wifi_password == "test-pass-123");
      CHECK(old.room_url == "https://live.douyin.com/914173373284" && old.deepseek_key == "unit-test-key");
      CHECK(old.products == "火象商品资料" && !old.tts_enabled && old.tts_key.empty());
      auto migrated = decode_config(view(encode_config(old)));
      CHECK(migrated.products == old.products && migrated.wifi_password == old.wifi_password && !migrated.tts_enabled);
      Config c; c.tts_enabled=true; c.tts_key="unit-test-not-a-secret";
      c.tts_region="eastasia"; c.tts_voice="zh-CN-XiaoxiaoNeural"; c.volume=70; c.speech_rate=150;
      auto blob = encode_config(c); auto d = decode_config(view(blob));
      CHECK(d.tts_enabled && d.tts_key == c.tts_key && d.tts_region == c.tts_region);
      CHECK(d.tts_voice == c.tts_voice && d.volume == 70 && d.speech_rate == 150);
      for (size_t n=0; n<blob.size(); ++n) reject([&] { decode_config({blob.data(),n}); });
      for (const auto &region : {"eastasia.evil", "https://evil", "EASTASIA", "a/b", "a\n"}) {
        auto bad=c; bad.tts_region=region; reject([&] { encode_config(bad); });
      }
      for (unsigned v : {71u, 100u, 256u}) { auto bad=c; bad.volume=v; reject([&] { encode_config(bad); }); }
      for (unsigned v : {0u, 99u, 151u, 256u}) { auto bad=c; bad.speech_rate=v; reject([&] { encode_config(bad); }); }
      auto bad=c; bad.tts_key=""; CHECK(decode_config(view(encode_config(bad))).tts_key.empty());
      bad=c; bad.tts_key="bad\r\nheader"; reject([&] { encode_config(bad); });
      bad=c; bad.tts_voice="evil\"/>"; reject([&] { encode_config(bad); });
      bad=c; bad.tts_region=""; CHECK(decode_config(view(encode_config(bad))).tts_region.empty());
      blob[25]=2; reject([&] { decode_config(view(blob)); });
    });
    test("SSML escaping, bounded PCM and gain", [] {
      Config c; c.tts_region="eastasia";
      CHECK(tts_url(c) == "https://eastasia.tts.speech.microsoft.com/cognitiveservices/v1");
      auto xml = tts_ssml(c, "火象<&>\"'\x01");
      CHECK(xml.find("火象&lt;&amp;&gt;&quot;&apos; ") != std::string::npos);
      CHECK(xml.find("rate=\"+20%\"") != std::string::npos);
      reject([&] { tts_ssml(c, ""); });
      reject([&] { tts_ssml(c, std::string(1025,'a')); });
      reject([&] { tts_ssml(c, std::string("\xff",1)); });
      reject([&] { tts_ssml(c, std::string("a\0b",3)); });
      CHECK(!valid_pcm({nullptr,320}));
      V pcm(320,0); CHECK(valid_pcm(view(pcm)));
      pcm[0]='<'; CHECK(valid_pcm(view(pcm))); // legitimate sample, not an XML document
      CHECK(!valid_pcm({pcm.data(),319})); CHECK(!valid_pcm({pcm.data(),321}));
      std::memcpy(pcm.data(),"RIFF0000WAVE",12); CHECK(!valid_pcm(view(pcm)));
      std::memcpy(pcm.data(),"ID3",3); CHECK(!valid_pcm(view(pcm)));
      V max(AUDIO_MAX_BYTES,0); CHECK(valid_pcm(view(max))); max.resize(AUDIO_MAX_BYTES+2); CHECK(!valid_pcm(view(max)));
      for (unsigned v=0; v<=100; ++v) {
        CHECK(scale_pcm(32767,v) == 32767 * int(std::min(v,70u)) / 100);
        CHECK(scale_pcm(-32768,v) == -32768 * int(std::min(v,70u)) / 100);
      }
      CHECK(scale_pcm(1000,0)==0);
    });
    test("journal valid lines and interrupted tail recovery", [] {
      std::string path = scratch + "/journal";
      write(path, "valid\nvalid\ninterrupted");
      auto callback = [](const std::string &s) { return s == "valid"; };
      auto scan = scan_journal(path.c_str(), callback);
      CHECK(scan.exists && scan.valid && scan.incomplete_tail && scan.lines == 2 &&
            scan.valid_bytes == 12);
      CHECK(truncate_incomplete_tail(path.c_str(), scan));
      scan = scan_journal(path.c_str(), callback);
      CHECK(scan.valid && !scan.incomplete_tail && scan.total_bytes == 12 && scan.lines == 2);
      write(path, "interrupted");
      scan = scan_journal(path.c_str(), callback);
      CHECK(scan.valid && scan.valid_bytes == 0 && scan.incomplete_tail);
      CHECK(truncate_incomplete_tail(path.c_str(), scan));
      CHECK(read(path).empty());
    });
    test("descriptor journal durable append, rotation and read errors", [] {
      const std::string path = scratch + "/descriptor-journal";
      CHECK(reset_journal(path.c_str()));
      CHECK(append_journal_line(path.c_str(), "first"));
      CHECK(append_journal_line(path.c_str(), "second"));
      std::vector<std::string> rows;
      auto scan = scan_journal(path.c_str(), [&](const std::string &row) {
        rows.push_back(row); return true;
      });
      CHECK(scan.valid && scan.lines == 2 && scan.valid_bytes == 13 && !scan.incomplete_tail);
      CHECK(rows == std::vector<std::string>({"first", "second"}));
      CHECK(!append_journal_line(path.c_str(), ""));
      CHECK(!append_journal_line(path.c_str(), "bad\nline"));
      CHECK(!append_journal_line(path.c_str(), "bad\rline"));
      CHECK(!append_journal_line(path.c_str(), std::string("bad\0line",8)));
      CHECK(!append_journal_line(path.c_str(), std::string(65536,'a')));
      CHECK(scan_journal(path.c_str(), [](const std::string &) { return true; }).lines == 2);
      CHECK(reset_journal(path.c_str()));
      const std::string large(65535,'x');
      CHECK(append_journal_line(path.c_str(), large));
      unsigned progress = 0;
      scan = scan_journal(path.c_str(), [&](const std::string &row) { return row == large; },
                          [&] { ++progress; });
      CHECK(scan.valid && scan.lines == 1 && scan.valid_bytes == 65536);
      CHECK(progress >= 17); // all chunks plus final EOF: scheduler can run between reads
      CHECK(!scan_journal(path.c_str(), [](const std::string &) { return false; }).valid);
      CHECK(!scan_journal(scratch.c_str(), [](const std::string &) { return true; }).valid);
      CHECK(!append_journal_line((scratch + "/absent/child").c_str(), "valid"));
      CHECK(!reset_journal(scratch.c_str()));
    });
    test("journal complete corruption preserved; no silent formatting", [] {
      std::string path = scratch + "/corrupt";
      for (std::string data : {std::string("valid\ncorrupt\n"), std::string("\n"),
                               std::string("abc\0xyz", 7), std::string(65536, 'x')}) {
        write(path, data);
        auto before = read(path);
        auto scan = scan_journal(path.c_str(), [](const std::string &s) { return s == "valid"; });
        CHECK(!scan.valid);
        CHECK(!truncate_incomplete_tail(path.c_str(), scan));
        CHECK(read(path) == before);
      }
      auto scan =
          scan_journal((scratch + "/missing").c_str(), [](const std::string &) { return true; });
      CHECK(!scan.exists && scan.valid && !scan.incomplete_tail);
    });
    test("bounded deterministic fuzz (5000 iterations, ASan/UBSan)", [] {
      std::mt19937 rng(20261011);
      for (unsigned i = 0; i < 5000; ++i) {
        V b(rng() % 512);
        for (auto &v : b)
          v = uint8_t(rng());
        try {
          Proto p(view(b));
          p.text(1);
          p.number(2);
        } catch (const std::runtime_error &) {
        }
        try {
          decode_packet(view(b), "123456");
        } catch (const std::runtime_error &) {
        }
        try {
          decode_config(view(b));
        } catch (const std::runtime_error &) {
        }
        valid_utf8(view(b));
      }
      CHECK(true);
    });
    std::cout
        << "SUCCESS: " << cases << " cases; " << assertions
        << " assertions; 5000 synthetic fuzz iterations.\n"
        << "No browser/network/device used; synthetic gifts are NOT real-gift verification.\n";
  } catch (const std::exception &e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
  }
}
