#include "display.h"
#include "app.h"
#include "screen.h"
#include "control.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_io_interface.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
static live::ScreenHistory history;
void display_recorded_event(const live::Event &event) {
  Guard lock;
  history.accept(event);
}
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
extern const uint8_t font_data[] asm("_binary_font16_bin_start");
extern const uint8_t font_end[] asm("_binary_font16_bin_end");
static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t io;
static SemaphoreHandle_t transfer_done;
static uint16_t *framebuffer, *dma_strip;
static constexpr int W = 240, H = 240, STRIP = 16;
static uint64_t frame_count;
static bool completed(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *) {
  BaseType_t higher = pdFALSE;
  xSemaphoreGiveFromISR(transfer_done, &higher);
  return higher == pdTRUE;
}
static uint16_t wire(uint16_t c) { return (c >> 8) | (c << 8); }
static const uint8_t *glyph(uint32_t c) {
  const uint32_t ranges[][2] = {{0x20,0x7e},{0x25a1,0x25a1},{0x3000,0x303f},{0x4e00,0x9fff},{0xff00,0xffef}};
  size_t offset = 0;
  for (auto &r : ranges) {
    if (c >= r[0] && c <= r[1]) return font_data + (offset+c-r[0])*32;
    offset += r[1]-r[0]+1;
  }
  return font_data + 95*32; // Unsupported emoji/extension characters are a visible square.
}
static void text(int x, int y, const std::string &s, uint16_t color) {
  for (uint32_t c : live::screen_scalars(s)) {
    int width = c < 128 ? 8 : 16;
    if (x+width > W-8) break;
    auto g = glyph(c);
    for (int row = 0; row < 16 && y+row < H; ++row) {
      uint16_t bits = (uint16_t(g[row*2]) << 8) | g[row*2+1];
      for (int col = 0; col < width; ++col)
        if (bits & (1u << (15-col))) framebuffer[(y+row)*W+x+col] = wire(color);
    }
    x += width;
  }
}
// Bounded rectangles avoid relying on emoji/speaker glyphs in the small CJK font.
static void rect(int x, int y, int width, int height, uint16_t color) {
  const int left = std::max(0, x), right = std::min(W, x+width);
  for (int row = std::max(0, y); row < std::min(H, y+height); ++row)
    for (int col = left; col < right; ++col) framebuffer[row*W+col] = wire(color);
}
static esp_err_t flush() {
  for (int y = 0; y < H; y += STRIP) {
    memcpy(dma_strip, framebuffer+y*W, W*STRIP*sizeof(uint16_t));
    auto err = esp_lcd_panel_draw_bitmap(panel, 0, y, W, y+STRIP, dma_strip);
    if (err != ESP_OK) return err;
    // SPI color transfers are asynchronous. No reuse until the completion ISR.
    // On timeout the task stops forever; buffers/handles remain alive (no unsafe DMA free).
    if (xSemaphoreTake(transfer_done, pdMS_TO_TICKS(2000)) != pdTRUE) return ESP_ERR_TIMEOUT;
  }
  ++frame_count;
  return ESP_OK;
}
static esp_err_t init() {
  auto err = rtc_gpio_hold_dis(GPIO_NUM_21);
  if (err != ESP_OK) return err;
  if ((err = rtc_gpio_init(GPIO_NUM_21)) != ESP_OK ||
      (err = rtc_gpio_set_direction(GPIO_NUM_21, RTC_GPIO_MODE_OUTPUT_ONLY)) != ESP_OK ||
      (err = rtc_gpio_set_level(GPIO_NUM_21, 1)) != ESP_OK) return err;
  gpio_config_t bl{}; bl.pin_bit_mask = 1ULL << 13; bl.mode = GPIO_MODE_OUTPUT;
  if ((err = gpio_config(&bl)) != ESP_OK) return err;
  gpio_set_level(GPIO_NUM_13, 0);
  framebuffer = static_cast<uint16_t *>(heap_caps_malloc(W*H*2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  dma_strip = static_cast<uint16_t *>(heap_caps_malloc(W*STRIP*2, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
  transfer_done = xSemaphoreCreateBinary();
  if (!framebuffer || !dma_strip || !transfer_done || size_t(font_end-font_data) != 684544)
    return ESP_ERR_NO_MEM;
  spi_bus_config_t bus{};
  bus.mosi_io_num = GPIO_NUM_10; bus.sclk_io_num = GPIO_NUM_9;
  bus.miso_io_num = bus.quadwp_io_num = bus.quadhd_io_num = GPIO_NUM_NC;
  bus.max_transfer_sz = W*STRIP*2;
  if ((err = spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO)) != ESP_OK) return err;
  esp_lcd_panel_io_spi_config_t cfg{};
  cfg.cs_gpio_num = GPIO_NUM_14; cfg.dc_gpio_num = GPIO_NUM_8; cfg.spi_mode = 3;
  cfg.pclk_hz = 40*1000*1000; cfg.trans_queue_depth = 1;
  cfg.lcd_cmd_bits = cfg.lcd_param_bits = 8; cfg.on_color_trans_done = completed;
  if ((err = esp_lcd_new_panel_io_spi(SPI3_HOST, &cfg, &io)) != ESP_OK) return err;
  esp_lcd_panel_dev_config_t dev{};
  dev.reset_gpio_num = GPIO_NUM_18; dev.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB; dev.bits_per_pixel = 16;
  if ((err = esp_lcd_new_panel_st7789(io, &dev, &panel)) != ESP_OK ||
      (err = esp_lcd_panel_reset(panel)) != ESP_OK ||
      (err = esp_lcd_panel_init(panel)) != ESP_OK ||
      (err = esp_lcd_panel_swap_xy(panel, false)) != ESP_OK ||
      (err = esp_lcd_panel_mirror(panel, false, false)) != ESP_OK ||
      (err = esp_lcd_panel_invert_color(panel, true)) != ESP_OK ||
      (err = esp_lcd_panel_disp_on_off(panel, true)) != ESP_OK) return err;
  return ESP_OK;
}
static void display_task(void *) {
  auto err = init();
  if (err != ESP_OK) {
    { Guard lock; runtime.display_state = "init_failed"; runtime.display_quiescent = true; }
    printf("CHENGGE_DISPLAY init_failed error=%s\n", esp_err_to_name(err));
    vTaskDelete(nullptr); return;
  }
  std::string last; int64_t next_log = 0;
  for (;;) {
    bool off;
    { Guard lock; off = runtime.shutting_down; }
    if (off) {
      gpio_set_level(GPIO_NUM_13, 0);
      esp_lcd_panel_disp_on_off(panel, false);
      { Guard lock; runtime.display_quiescent = true; }
      vTaskDelete(nullptr); return;
    }
    live::ScreenInput s;
    {
      Guard lock;
      s.paused = runtime.paused; s.volume = settings.volume;
      s.volume_feedback = runtime.volume_hud.visible(esp_timer_get_time()/1000);
      s.control_code = runtime.control_code;
      s.state = runtime.state; s.reason = runtime.reason; s.ip = runtime.station_ip;
      s.audio_state = runtime.audio_state;
      s.wifi = runtime.wifi; s.connected = runtime.connected; s.storage = runtime.storage_ready;
      s.restart = runtime.restart_required; s.ap_ssid = runtime.ap_ssid; s.ap_password = runtime.ap_password;
      s.ssid = settings.ssid; s.room_url = settings.room_url;
      s.auto_reply = settings.auto_reply; s.key_set = !settings.deepseek_key.empty(); s.history = history;
    }
    s.signer = signer_available();
    auto p = live::screen_page(s, esp_timer_get_time()/4000000);
    std::string signature = p.header + "\n" + p.title + (s.wifi ? "\n联网" : "\n离线");
    if (p.volume_feedback) signature += "\nhud:" + std::to_string(p.volume);
    for (auto &line : p.lines) signature += "\n"+line;
    for (auto &line : p.footer) signature += "\nfooter:"+line;
    if (signature != last) {
      constexpr uint16_t bg = 0x0841, divider = 0x2945, muted = 0x9cf3, cyan = 0x5e7f;
      const uint16_t accent = s.paused ? 0xfd20 : p.running ? 0x4f2d : 0xffe0;
      std::fill(framebuffer, framebuffer+W*H, wire(bg));
      rect(0, 0, W, 22, p.volume_feedback ? 0x11a6 : 0x10a3);
      text(8, 3, p.header, p.volume_feedback && p.volume == 0 ? muted : cyan);
      if (p.volume_feedback) {
        // Full track = the permitted 70% ceiling, not a claim of 100% output.
        rect(88, 8, 88, 6, divider);
        rect(88, 8, (p.volume*88+35)/70, 6, p.volume == 70 ? 0xfd20 : cyan);
        rect(88, 16, 1, 2, muted); rect(175, 16, 1, 2, muted);
      }
      text(192, 3, s.wifi ? "联网" : "离线", s.wifi ? 0x4f2d : 0xfd20);
      rect(8, 25, 3, 16, accent);
      text(16, 25, p.title, accent);
      rect(8, 43, 224, 1, divider);
      for (size_t i = 0; i < p.lines.size() && i < 9; ++i) {
        const auto &line = p.lines[i];
        uint16_t color = line.rfind("ID:", 0) == 0 ? muted :
          line.rfind("弹幕：", 0) == 0 || line.rfind("回复", 0) == 0 ? cyan : 0xffff;
        text(8, 47+int(i)*17, line, color);
      }
      rect(8, 201, 224, 1, divider);
      for (size_t i = 0; i < p.footer.size() && i < 2; ++i)
        text(8, 204+int(i)*17, p.footer[i], i == 0 ? muted : cyan);
      err = flush();
      if (err != ESP_OK) {
        { Guard lock; runtime.display_state = "transfer_failed"; runtime.display_quiescent = true; }
        printf("CHENGGE_DISPLAY transfer_failed error=%s\n", esp_err_to_name(err));
        vTaskDelete(nullptr); return;
      }
      gpio_set_level(GPIO_NUM_13, 1);
      { Guard lock; runtime.display_state = "ready"; runtime.display_frames = frame_count; }
      last = signature;
    }
    if (esp_timer_get_time() >= next_log) {
      // State codes/metrics only: never echo provisioning password or viewer text.
      printf("CHENGGE_DISPLAY ready=1 frames=%llu state=%s running=%d control_lan=%d footer_rows=%u\n",
             static_cast<unsigned long long>(frame_count), s.state.c_str(), p.running ? 1 : 0,
             s.wifi && live::control_lan_ip(s.ip) && !s.control_code.empty(), unsigned(p.footer.size()));
      next_log = esp_timer_get_time()+10000000;
    }
    // Fast key feedback; SPI flush remains dirty-only, never 20 full frames/sec at idle.
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
#endif
void start_display() {
#if CONFIG_CHENGGE_DISPLAY_XINGZHI_154
  { Guard lock; runtime.display_state = "starting"; }
  if (xTaskCreate(display_task, "live_display", 8192, nullptr, 1, nullptr) != pdPASS) {
    Guard lock; runtime.display_state = "task_failed"; runtime.display_quiescent = true;
  }
#endif
}
