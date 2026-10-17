#include "buttons.h"
#include "config.h"
#include "minimax.h"
#include "minimax_json.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
using namespace live;
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) throw std::runtime_error(#x); } while (0)
static Bytes bytes(const std::string &s) { return {reinterpret_cast<const uint8_t *>(s.data()),s.size()}; }
int main() {
  Key middle; CHECK(middle.tick(false,40,true)==KeyAction::none);
  CHECK(middle.tick(true,100,true)==KeyAction::none);
  CHECK(middle.tick(false,110,true)==KeyAction::none); // bounce
  CHECK(middle.tick(false,160,true)==KeyAction::none);
  CHECK(middle.tick(true,200,true)==KeyAction::none);
  CHECK(middle.tick(true,240,true)==KeyAction::none);
  CHECK(middle.tick(false,350,true)==KeyAction::none);
  CHECK(middle.tick(false,390,true)==KeyAction::click);
  CHECK(middle.tick(false,430,true)==KeyAction::none);
  middle.tick(true,500,true); middle.tick(true,540,true);
  CHECK(middle.tick(true,3539,true)==KeyAction::none);
  CHECK(middle.tick(true,3540,true)==KeyAction::shutdown);
  CHECK(middle.tick(true,5000,true)==KeyAction::none);
  middle.tick(false,5100,true); CHECK(middle.tick(false,5140,true)==KeyAction::none);
  Key boot; CHECK(boot.tick(true,0,true)==KeyAction::none);
  CHECK(boot.tick(true,4000,true)==KeyAction::none);
  boot.tick(false,4100,true); CHECK(boot.tick(false,4140,true)==KeyAction::none);
  boot.tick(true,4200,true); boot.tick(true,4240,true);
  boot.tick(false,4300,true); CHECK(boot.tick(false,4340,true)==KeyAction::click);
  Key side; side.tick(false,40,false); side.tick(true,100,false);
  CHECK(side.tick(true,140,false)==KeyAction::click);
  CHECK(side.tick(true,639,false)==KeyAction::none);
  CHECK(side.tick(true,640,false)==KeyAction::repeat);
  CHECK(side.tick(true,819,false)==KeyAction::none);
  CHECK(side.tick(true,820,false)==KeyAction::repeat);
  side.tick(false,900,false); CHECK(side.tick(false,940,false)==KeyAction::none);
  CHECK(side.tick(false,2000,false)==KeyAction::none);
  CHECK(volume_step(25,-5)==20 && volume_step(25,5)==30);
  CHECK(volume_step(0,-5)==0 && volume_step(70,5)==70 && volume_step(68,5)==70);

  VolumeHud hud;
  CHECK(!hud.visible(0) && !hud.visible(999999));
  hud.update(false,100); CHECK(!hud.visible(100));
  hud.update(true,200); CHECK(hud.visible(200));
  CHECK(hud.visible(100000)); // Holding at a limit still shows feedback indefinitely.
  hud.update(false,100010);
  CHECK(hud.visible(100010) && hud.visible(101209));
  CHECK(!hud.visible(101210) && !hud.visible(500000));
  hud.update(true,500010); CHECK(hud.visible(500010));
  hud.update(false,500100); hud.update(false,500900);
  CHECK(!hud.visible(501300)); // Idle sampling cannot extend the timeout.
  hud.update(true,502000); hud.update(false,502100);
  hud.update(true,502800); CHECK(hud.visible(505000));
  hud.update(false,505000); CHECK(hud.visible(506199)); CHECK(!hud.visible(506200));
  // Real key/hud integration: startup-held, bounce, limit hit, repeat and release.
  Key boot_side; VolumeHud boot_hud;
  for (uint64_t t=0;t<=5000;t+=10) {
    CHECK(boot_side.tick(true,t,false)==KeyAction::none);
    boot_hud.update(boot_side.down(),t); CHECK(!boot_hud.visible(t));
  }
  boot_side.tick(false,5010,false); boot_side.tick(false,5050,false);
  CHECK(!boot_side.down());
  boot_side.tick(true,5100,false); boot_side.tick(false,5120,false);
  boot_side.tick(false,5160,false); CHECK(!boot_side.down());
  boot_hud.update(boot_side.down(),5160); CHECK(!boot_hud.visible(5160));
  boot_side.tick(true,5200,false); CHECK(!boot_side.down());
  CHECK(boot_side.tick(true,5240,false)==KeyAction::click);
  boot_hud.update(boot_side.down(),5240); CHECK(boot_hud.visible(5240));
  unsigned limited_volume=70; CHECK(volume_step(limited_volume,5)==70);
  CHECK(boot_side.tick(true,5740,false)==KeyAction::repeat);
  boot_hud.update(boot_side.down(),5740); CHECK(boot_hud.visible(9000));
  boot_side.tick(false,9100,false); boot_hud.update(boot_side.down(),9100);
  CHECK(boot_hud.visible(9100)); // Release debounce keeps it shown.
  boot_side.tick(false,9140,false); boot_hud.update(boot_side.down(),9140);
  CHECK(!boot_side.down() && boot_hud.visible(10339) && !boot_hud.visible(10340));

  Config c; c.tts_enabled=true; c.tts_key="minimax-test-only"; c.minimax_voice="female-tianmei";
  auto blob=encode_config(c); auto copy=decode_config({blob.data(),blob.size()});
  CHECK(copy.tts_provider=="minimax" && copy.minimax_voice==c.minimax_voice && copy.tts_key==c.tts_key);
  // Recreate exact CGL2 layout; legacy Azure key must not cross providers.
  size_t suffix=4+c.tts_provider.size()+4+c.minimax_voice.size();
  blob.resize(blob.size()-suffix); blob[3]='2'; copy=decode_config({blob.data(),blob.size()});
  CHECK(copy.tts_provider=="azure" && copy.tts_key==c.tts_key);
  for (auto bad : {std::string("evil"),std::string("https://relay")}) {
    bool rejected=false; c.tts_provider=bad; try { encode_config(c); } catch (...) { rejected=true; } CHECK(rejected);
  }
  c.tts_provider="minimax"; c.minimax_voice="not-allowed";
  bool rejected=false; try { encode_config(c); } catch (...) { rejected=true; } CHECK(rejected);

  Sse sse; std::vector<std::string> events;
  auto collect=[&](const std::string &e) { events.push_back(e); return true; };
  std::string wire=":keepalive\r\nevent: message\r\nid: 1\r\ndata: a\r\ndata:b\r\n\r\ndata: c\n\n";
  for (size_t i=0;i<wire.size();++i) CHECK(sse.feed({reinterpret_cast<const uint8_t *>(wire.data()+i),1},collect));
  CHECK(sse.complete() && events==std::vector<std::string>({"a\nb","c"}));
  Sse partial; CHECK(partial.feed(bytes("data: partial\n"),collect)); CHECK(!partial.complete());
  Sse malformed; CHECK(!malformed.feed(bytes("garbage\n\n"),collect)); CHECK(!malformed.complete());
  Sse nul; CHECK(!nul.feed(bytes(std::string("data:x\0\n\n",10)),collect));
  Sse large; CHECK(!large.feed(bytes("data:"+std::string(Sse::MAX_EVENT,'x')),collect));
  Sse failure; CHECK(!failure.feed(bytes("data:x\n\n"),[](const std::string &){return false;}));
  uint8_t pcm[1024]{}; size_t used=0;
  CHECK(append_pcm_hex("00fF1080",pcm,sizeof(pcm),used)); CHECK(used==4 && pcm[1]==255 && pcm[3]==128);
  CHECK(!append_pcm_hex("00gg",pcm,sizeof(pcm),used)); CHECK(used==4);
  CHECK(!append_pcm_hex("0",pcm,sizeof(pcm),used)); CHECK(used==4);
  CHECK(!append_pcm_hex("0000",pcm,5,used)); CHECK(used==4);
  CHECK(append_pcm_hex("",pcm,sizeof(pcm),used));
  bool terminal=false; used=0;
  CHECK(minimax_event(R"({"data":{"audio":"0000807f","status":1},"base_resp":{"status_code":0}})",pcm,sizeof(pcm),used,terminal));
  CHECK(used==4 && !terminal);
  CHECK(minimax_event(R"({"data":{"status":2},"extra_info":{"audio_sample_rate":16000,"audio_channel":1,"audio_format":"pcm"},"base_resp":{"status_code":0}})",pcm,sizeof(pcm),used,terminal));
  CHECK(terminal && used==4); // final excludes aggregated audio
  CHECK(!minimax_event("{}",pcm,sizeof(pcm),used,terminal));
  for (const auto &bad : {
      "{}", "[]", "not json", "{} trailing",
      R"({"data":{"audio":"00","status":1},"base_resp":{"status_code":1004}})",
      R"({"data":{"audio":"zz","status":1},"base_resp":{"status_code":0}})",
      R"({"data":{"audio":"0","status":1},"base_resp":{"status_code":0}})",
      R"({"data":{"audio":123,"status":1},"base_resp":{"status_code":0}})",
      R"({"data":{"status":3},"base_resp":{"status_code":0}})",
      R"({"data":{"status":2},"extra_info":{"audio_sample_rate":24000,"audio_channel":1,"audio_format":"pcm"},"base_resp":{"status_code":0}})",
      R"({"data":{"status":2},"extra_info":{"audio_sample_rate":16000,"audio_channel":2,"audio_format":"pcm"},"base_resp":{"status_code":0}})",
      R"({"data":{"status":2},"extra_info":{"audio_sample_rate":16000,"audio_channel":1,"audio_format":"mp3"},"base_resp":{"status_code":0}})",
      R"({"data":{"audio":"00\u0000FF","status":1},"base_resp":{"status_code":0}})"}) {
    used=0; terminal=false; CHECK(!minimax_event(bad,pcm,sizeof(pcm),used,terminal)); CHECK(!terminal);
  }
  std::cout << "PASS controls/MiniMax: " << checks << " checks (debounce, held boot, repeat, config migration, bounded SSE, PCM, actual cJSON response parser)\n";
}
