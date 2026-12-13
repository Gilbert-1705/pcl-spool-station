#include "ui/boot.hpp"

#include <Arduino.h>
#include <lvgl.h>

#include <string>

#include "ui/fonts/pss_fonts.h"

namespace pss {
namespace {

// The colours of the project's pictures (title image and icons).
constexpr std::uint32_t kBack = 0x121417;
constexpr std::uint32_t kPanel = 0x2A2F36;
constexpr std::uint32_t kLine = 0x3A414B;
constexpr std::uint32_t kGrey = 0x5A616B;
constexpr std::uint32_t kLight = 0x8A919C;
constexpr std::uint32_t kWhite = 0xF4F5F7;
constexpr std::uint32_t kOrange = 0xFF7A1A;

constexpr std::uint32_t kStepMs = 12;       // one gram of the count
constexpr std::uint32_t kHoldMs = 500;      // 100 g stays this long
constexpr std::uint32_t kGiveUpMs = 12000;  // no server by then: on anyway

lv_obj_t* screen = nullptr;
lv_obj_t* fill = nullptr;
lv_obj_t* count = nullptr;
int target = 0;
int shown = 0;
std::uint32_t started = 0;
std::uint32_t lastStep = 0;
std::uint32_t fullSince = 0;

lv_obj_t* box(lv_obj_t* parent, int x, int y, int w, int h, std::uint32_t color, int radius) {
  lv_obj_t* o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

lv_obj_t* circle(lv_obj_t* parent, int cx, int cy, int r, std::uint32_t color) {
  return box(parent, cx - r, cy - r, 2 * r, 2 * r, color, LV_RADIUS_CIRCLE);
}

void border(lv_obj_t* o, std::uint32_t color, int width) {
  lv_obj_set_style_border_color(o, lv_color_hex(color), 0);
  lv_obj_set_style_border_width(o, width, 0);
}

lv_obj_t* text(lv_obj_t* parent, const char* s, const lv_font_t* font, std::uint32_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, s);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  return l;
}

// A quarter ring, for the NFC field beside the spool.
void wave(lv_obj_t* parent, int cx, int cy, int r, lv_opa_t opa) {
  lv_obj_t* a = lv_arc_create(parent);
  lv_obj_remove_style_all(a);
  lv_obj_set_size(a, 2 * r, 2 * r);
  lv_obj_set_pos(a, cx - r, cy - r);
  lv_arc_set_bg_angles(a, 280, 350);
  lv_obj_set_style_arc_width(a, 5, LV_PART_MAIN);
  lv_obj_set_style_arc_color(a, lv_color_hex(kOrange), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(a, opa, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
  lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
}

void draw() {
  lv_arc_set_value(fill, shown);
  lv_label_set_text(count, (std::to_string(shown) + " g").c_str());
}

// step moves the shown count one gram towards the target when it is time.
void step(std::uint32_t now) {
  if (shown >= target || now - lastStep < kStepMs) return;
  lastStep = now;
  ++shown;
  draw();
}

}  // namespace

void bootBegin() {
  screen = lv_obj_create(nullptr);
  lv_obj_remove_style_all(screen);
  lv_obj_set_style_bg_color(screen, lv_color_hex(kBack), 0);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
  lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

  // The spool, face on, standing on the scale; the filament fills it.
  constexpr int cx = 122;
  constexpr int cy = 142;
  lv_obj_t* flange = circle(screen, cx, cy, 82, kPanel);
  border(flange, kLine, 3);
  fill = lv_arc_create(screen);
  lv_obj_remove_style_all(fill);
  lv_obj_set_size(fill, 128, 128);
  lv_obj_set_pos(fill, cx - 64, cy - 64);
  lv_arc_set_rotation(fill, 270);
  lv_arc_set_bg_angles(fill, 0, 360);
  lv_arc_set_range(fill, 0, 100);
  lv_obj_set_style_arc_width(fill, 34, LV_PART_MAIN);
  lv_obj_set_style_arc_color(fill, lv_color_hex(kGrey), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(fill, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_arc_width(fill, 34, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(fill, lv_color_hex(kOrange), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(fill, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_clear_flag(fill, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t* hub = circle(screen, cx, cy, 24, kBack);
  border(hub, kLight, 4);

  // An NFC tag on the flange and its field.
  lv_obj_t* tag = box(screen, cx + 50, cy - 70, 20, 14, kWhite, 3);
  lv_obj_set_style_bg_opa(tag, LV_OPA_90, 0);
  wave(screen, cx + 62, cy - 62, 20, LV_OPA_COVER);
  wave(screen, cx + 62, cy - 62, 34, LV_OPA_70);
  wave(screen, cx + 62, cy - 62, 48, LV_OPA_40);

  // The scale with its display.
  box(screen, 44, 224, 160, 8, kGrey, 4);
  lv_obj_t* base = box(screen, 24, 232, 216, 50, kPanel, 10);
  border(base, kLine, 2);
  box(screen, 38, 246, 50, 6, kLight, 3);
  box(screen, 38, 260, 34, 6, kLight, 3);
  lv_obj_t* display = box(screen, 112, 240, 118, 34, kBack, 6);
  border(display, kLine, 1);
  count = text(display, "0 g", &pss_font_28, kWhite);
  lv_obj_align(count, LV_ALIGN_RIGHT_MID, -8, 0);
  box(screen, 40, 282, 22, 7, kLine, 2);
  box(screen, 202, 282, 22, 7, kLine, 2);

  // The name, as on the title image.
  lv_obj_t* name = text(screen, "Spool", &pss_font_40, kWhite);
  lv_obj_set_pos(name, 266, 104);
  lv_obj_t* name2 = text(screen, "Station", &pss_font_40, kOrange);
  lv_obj_set_pos(name2, 266, 152);

  box(screen, 0, 314, 480, 6, kOrange, 0);

  target = 0;
  shown = 0;
  started = millis();
  lastStep = started;
  fullSince = 0;
  draw();
  lv_scr_load(screen);
  lv_timer_handler();
}

void bootProgress(int percent) {
  if (screen == nullptr) return;
  if (percent > target) target = percent > 100 ? 100 : percent;
  // Let the count catch up, but never hold the start for long.
  const std::uint32_t until = millis() + 400;
  while (shown < target && millis() < until) {
    step(millis());
    lv_timer_handler();
    delay(2);
  }
}

bool bootRunning() { return screen != nullptr; }

bool bootTick(bool wifi, bool portal, bool online, std::uint32_t nowMs) {
  if (screen == nullptr) return true;
  int want = target;
  if (wifi || portal) want = 90;
  if (online || portal || nowMs - started > kGiveUpMs) want = 100;
  if (want > target) target = want;
  step(nowMs);
  if (shown < 100) return false;
  if (fullSince == 0) fullSince = nowMs;
  return nowMs - fullSince >= kHoldMs;
}

void bootEnd() {
  if (screen == nullptr) return;
  lv_obj_t* old = screen;
  screen = nullptr;
  fill = nullptr;
  count = nullptr;
  lv_obj_del_async(old);
}

}  // namespace pss
