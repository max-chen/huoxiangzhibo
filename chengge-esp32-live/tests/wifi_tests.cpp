#include "wifi.h"
#include <cassert>
#include <iostream>
#include <stdexcept>
int main() {
  using live::WifiNetwork;
  std::vector<WifiNetwork> raw = {{"火象路由", "WPA2", -60, 1, false, true},
    {"火象路由", "WPA2", -30, 6, false, true}, {"<script>", "开放", -70, 11, true, true},
    {"", "WPA2", -20, 1, false, true}, {"5GHz", "WPA2", -20, 36, false, true},
    {std::string("a\0b", 3), "WPA2", -20, 1, false, true}, {std::string("\xff"), "WPA2", -20, 1, false, true}};
  auto choices = live::wifi_choices(raw);
  assert(choices.size() == 2 && choices[0].ssid == "火象路由" && choices[0].rssi == -30);
  assert(choices[1].open && choices[1].ssid == "<script>");
  for (int i=0;i<100;++i) raw.push_back({std::to_string(i), "WPA2", -80, 1, false, true});
  assert(live::wifi_choices(raw).size() == 32);
  assert(live::wifi_password_for("a", "old-password", "a", "", false) == "old-password");
  assert(live::wifi_password_for("a", "old-password", "b", "new-password", false) == "new-password");
  assert(live::wifi_password_for("a", "old-password", "b", "", true).empty());
  assert(live::wifi_password_for("a", "old-password", "", "", false).empty());
  bool rejected=false;
  try { live::wifi_password_for("a", "old-password", "b", "", false); }
  catch(const std::runtime_error &) { rejected=true; }
  assert(rejected);
  std::cout << "PASS Wi-Fi choices: dedup, RSSI sort, UTF-8, 2.4GHz channels, cap and credential isolation\n";
}
