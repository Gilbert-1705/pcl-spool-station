#include "hal/display.hpp"

#include <LovyanGFX.hpp>
#include <esp_heap_caps.h>
#include <lvgl.h>

#include "hal/board.hpp"

namespace pss {
namespace {

class Panel : public lgfx::LGFX_Device {
 public:
  Panel() {
    {
      auto cfg = bus_.config();
      cfg.freq_write = board::lcd_write_hz;
      cfg.pin_wr = board::lcd_wr;
      cfg.pin_rd = -1;
      cfg.pin_rs = board::lcd_rs;
      cfg.pin_d0 = board::lcd_d[0];
      cfg.pin_d1 = board::lcd_d[1];
      cfg.pin_d2 = board::lcd_d[2];
      cfg.pin_d3 = board::lcd_d[3];
      cfg.pin_d4 = board::lcd_d[4];
      cfg.pin_d5 = board::lcd_d[5];
      cfg.pin_d6 = board::lcd_d[6];
      cfg.pin_d7 = board::lcd_d[7];
      bus_.config(cfg);
      panel_.setBus(&bus_);
    }
    {
      auto cfg = panel_.config();
      cfg.pin_cs = -1;
      cfg.pin_rst = board::lcd_rst;
      cfg.pin_busy = -1;
      cfg.panel_width = board::height;  // native portrait
      cfg.panel_height = board::width;
      cfg.offset_rotation = 0;
      cfg.readable = false;
      cfg.invert = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      panel_.config(cfg);
    }
    {
      auto cfg = light_.config();
      cfg.pin_bl = board::lcd_bl;
      cfg.invert = false;
      cfg.freq = 44100;
      cfg.pwm_channel = 7;
      light_.config(cfg);
      panel_.setLight(&light_);
    }
    {
      auto cfg = touch_.config();
      cfg.x_min = 0;
      cfg.x_max = board::height - 1;
      cfg.y_min = 0;
      cfg.y_max = board::width - 1;
      cfg.pin_int = board::touch_int;
      cfg.bus_shared = false;
      cfg.offset_rotation = 0;
      cfg.i2c_port = -1;  // software I2C
      cfg.i2c_addr = board::touch_addr;
      cfg.pin_sda = board::touch_sda;
      cfg.pin_scl = board::touch_scl;
      cfg.freq = 400000;
      touch_.config(cfg);
      panel_.setTouch(&touch_);
    }
    setPanel(&panel_);
  }

 private:
  lgfx::Bus_Parallel8 bus_;
  lgfx::Panel_ST7796 panel_;
  lgfx::Light_PWM light_;
  lgfx::Touch_FT5x06 touch_;
};

Panel lcd;
lv_disp_draw_buf_t drawBuf;
lv_disp_drv_t dispDrv;
lv_indev_drv_t touchDrv;

constexpr int kBufLines = 40;

void flush(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* colors) {
  const int w = area->x2 - area->x1 + 1;
  const int h = area->y2 - area->y1 + 1;
  lcd.startWrite();
  lcd.setAddrWindow(area->x1, area->y1, w, h);
  lcd.writePixels(reinterpret_cast<lgfx::rgb565_t*>(&colors->full), w * h);
  lcd.endWrite();
  lv_disp_flush_ready(drv);
}

void readTouch(lv_indev_drv_t*, lv_indev_data_t* data) {
  std::uint16_t x = 0;
  std::uint16_t y = 0;
  if (lcd.getTouch(&x, &y)) {
    data->state = LV_INDEV_STATE_PR;
    data->point.x = static_cast<lv_coord_t>(x);
    data->point.y = static_cast<lv_coord_t>(y);
  } else {
    data->state = LV_INDEV_STATE_REL;
  }
}

}  // namespace

bool displayBegin(bool flipped, std::uint8_t brightness) {
  if (!lcd.init()) return false;
  lcd.setRotation(flipped ? 3 : 1);
  lcd.setBrightness(brightness);
  lcd.fillScreen(TFT_BLACK);

  lv_init();

  const std::size_t pixels = static_cast<std::size_t>(board::width) * kBufLines;
  auto* a = static_cast<lv_color_t*>(heap_caps_malloc(pixels * sizeof(lv_color_t), MALLOC_CAP_DMA));
  auto* b = static_cast<lv_color_t*>(heap_caps_malloc(pixels * sizeof(lv_color_t), MALLOC_CAP_DMA));
  if (a == nullptr || b == nullptr) return false;
  lv_disp_draw_buf_init(&drawBuf, a, b, pixels);

  lv_disp_drv_init(&dispDrv);
  dispDrv.hor_res = board::width;
  dispDrv.ver_res = board::height;
  dispDrv.flush_cb = flush;
  dispDrv.draw_buf = &drawBuf;
  lv_disp_drv_register(&dispDrv);

  lv_indev_drv_init(&touchDrv);
  touchDrv.type = LV_INDEV_TYPE_POINTER;
  touchDrv.read_cb = readTouch;
  lv_indev_drv_register(&touchDrv);

  return true;
}

void displaySetFlipped(bool flipped) {
  lcd.setRotation(flipped ? 3 : 1);
  lv_obj_invalidate(lv_scr_act());
}

void displaySetBrightness(std::uint8_t brightness) { lcd.setBrightness(brightness); }

}  // namespace pss
