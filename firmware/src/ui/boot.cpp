#include "ui/boot.hpp"

#include <Arduino.h>
#include <lvgl.h>

#include <cstdio>
#include <ctime>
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
lv_obj_t* saver = nullptr;       // the screen saver's screen
lv_obj_t* saverPicture = nullptr;  // what moves on it
lv_obj_t* saverCount = nullptr;
std::uint32_t saverMoved = 0;
int saverStep = 0;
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

struct Motif {
  lv_obj_t* fill;
  lv_obj_t* count;
};

// backdrop makes a screen of its own in the pictures' background colour.
lv_obj_t* backdrop() {
  lv_obj_t* s = lv_obj_create(nullptr);
  lv_obj_remove_style_all(s);
  lv_obj_set_style_bg_color(s, lv_color_hex(kBack), 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_clear_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  return s;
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

// motif draws the project's picture into parent (480 x 320): a spool on a
// scale with its display, and the name. It hands back the filament ring and
// the display's text.
static Motif motif(lv_obj_t* parent) {

  // The spool, face on, standing on the scale; the filament fills it.
  constexpr int cx = 122;
  constexpr int cy = 142;
  lv_obj_t* flange = circle(parent, cx, cy, 82, kPanel);
  border(flange, kLine, 3);
  lv_obj_t* fill = lv_arc_create(parent);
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
  lv_obj_t* hub = circle(parent, cx, cy, 24, kBack);
  border(hub, kLight, 4);

  // An NFC tag on the flange and its field.
  lv_obj_t* tag = box(parent, cx + 50, cy - 70, 20, 14, kWhite, 3);
  lv_obj_set_style_bg_opa(tag, LV_OPA_90, 0);
  wave(parent, cx + 62, cy - 62, 20, LV_OPA_COVER);
  wave(parent, cx + 62, cy - 62, 34, LV_OPA_70);
  wave(parent, cx + 62, cy - 62, 48, LV_OPA_40);

  // The scale with its display.
  box(parent, 44, 224, 160, 8, kGrey, 4);
  lv_obj_t* base = box(parent, 24, 232, 216, 50, kPanel, 10);
  border(base, kLine, 2);
  box(parent, 38, 246, 50, 6, kLight, 3);
  box(parent, 38, 260, 34, 6, kLight, 3);
  lv_obj_t* display = box(parent, 112, 240, 118, 34, kBack, 6);
  border(display, kLine, 1);
  lv_obj_t* count = text(display, "0 g", &pss_font_28, kWhite);
  lv_obj_align(count, LV_ALIGN_RIGHT_MID, -8, 0);
  box(parent, 40, 282, 22, 7, kLine, 2);
  box(parent, 202, 282, 22, 7, kLine, 2);

  // The name, as on the title image.
  lv_obj_t* name = text(parent, "Spool", &pss_font_40, kWhite);
  lv_obj_set_pos(name, 266, 104);
  lv_obj_t* name2 = text(parent, "Station", &pss_font_40, kOrange);
  lv_obj_set_pos(name2, 266, 152);

  box(parent, 0, 314, 480, 6, kOrange, 0);

  return Motif{fill, count};
}

void bootBegin() {
  screen = backdrop();
  const Motif m = motif(screen);
  fill = m.fill;
  count = m.count;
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

// clockText is the local time as HH:MM, or "--:--" while the station has
// not had the time from the server yet (it takes it from the server's
// answers, pcl_client).
std::string clockText() {
  const time_t now = time(nullptr);
  tm local{};
  localtime_r(&now, &local);
  if (local.tm_year + 1900 < 2024) return "--:--";
  char buf[8];
  std::snprintf(buf, sizeof buf, "%02d:%02d", local.tm_hour, local.tm_min);
  return buf;
}

// The screen saver: the boot picture with the clock on the scale's display
// and a full spool. It moves by a pixel or two every few seconds, as OLED screens do.
void saverShow() {
  if (saver != nullptr) return;
  saver = backdrop();
  saverPicture = lv_obj_create(saver);
  lv_obj_remove_style_all(saverPicture);
  lv_obj_set_size(saverPicture, 480, 320);
  lv_obj_clear_flag(saverPicture, LV_OBJ_FLAG_SCROLLABLE);
  const Motif m = motif(saverPicture);
  lv_arc_set_value(m.fill, 100);
  saverCount = m.count;
  saverStep = 0;
  saverMoved = millis();
  saverTick(saverMoved);
  lv_scr_load(saver);
}

void saverTick(std::uint32_t nowMs) {
  if (saver == nullptr) return;
  lv_label_set_text(saverCount, clockText().c_str());
  constexpr std::uint32_t kMoveEveryMs = 4000;
  static const int kOffsets[][2] = {{0, 0}, {2, 1}, {1, 3}, {-1, 2}, {-2, 0}, {-1, -2}, {1, -1}};
  if (nowMs - saverMoved < kMoveEveryMs) return;
  saverMoved = nowMs;
  saverStep = (saverStep + 1) % static_cast<int>(sizeof kOffsets / sizeof kOffsets[0]);
  lv_obj_set_pos(saverPicture, kOffsets[saverStep][0], kOffsets[saverStep][1]);
}

bool saverOn() { return saver != nullptr; }

void saverHide(lv_obj_t* back) {
  if (saver == nullptr) return;
  lv_scr_load(back);
  lv_obj_t* old = saver;
  saver = nullptr;
  saverPicture = nullptr;
  saverCount = nullptr;
  lv_obj_del_async(old);
}

}  // namespace pss
