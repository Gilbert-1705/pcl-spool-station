#include "ui/ui.hpp"

#include <Arduino.h>
#include <lvgl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>

#include "app/app.hpp"
#include "core/codec.hpp"
#include "hal/board.hpp"
#include "hal/display.hpp"
#include "ui/boot.hpp"
#include "ui/fonts/pss_fonts.h"

namespace pss {
namespace {

View view;
Status status;
std::uint32_t seen = 0;
std::string drawnSignature;

lv_obj_t* root = nullptr;
lv_obj_t* weightLabel = nullptr;
lv_obj_t* steadyLabel = nullptr;
lv_obj_t* keyboard = nullptr;
lv_obj_t* content = nullptr;  // the scrolling area below the bar

// Callback payloads for the widgets of the screen on show; cleared on redraw.
struct Tap {
  Act act;
  int a;
  int b;
  float value;
  lv_obj_t* text;  // a textarea whose text goes with the action
};
std::deque<Tap> taps;

lv_style_t* buttonStyle = nullptr;  // text colour on accent buttons

// The skin's colours, set by applySkin.
lv_color_t kAccent;
lv_color_t kAccentText;
lv_color_t kOnAccent;
lv_color_t kText;
lv_color_t kMuted;
lv_color_t kError;
lv_color_t kSuccess;
lv_color_t kBar;
std::string appliedSkin;

// layoutRoot stacks the bar and the content in a column that fills the screen
// exactly; the screen itself never scrolls, so the bar stays in place.
void layoutRoot() {
  lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(root, 0, 0);
  lv_obj_set_style_pad_gap(root, 0, 0);
  lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
}

void applySkin(const Skin& skin) {
  const std::string key = skin.id + std::to_string(skin.accent) + std::to_string(skin.background) +
                          std::to_string(skin.text) + std::to_string(skin.secondary);
  if (key == appliedSkin) return;
  appliedSkin = key;

  kAccent = lv_color_hex(skin.accent);
  kAccentText = lv_color_hex(skin.accentText);
  kOnAccent = lv_color_hex(skin.onAccent);
  kText = lv_color_hex(skin.text);
  kMuted = lv_color_hex(skin.muted);
  kError = lv_color_hex(skin.error);
  kSuccess = lv_color_hex(skin.success);
  kBar = lv_color_hex(skin.bar);

  lv_theme_t* theme =
      lv_theme_default_init(lv_disp_get_default(), kAccent, lv_color_hex(skin.secondary), true, &pss_font_20);
  lv_disp_set_theme(lv_disp_get_default(), theme);

  // What the default theme does not take from the two colours above.
  static lv_style_t button;
  static lv_style_t screen;
  static bool made = false;
  if (!made) {
    lv_style_init(&button);
    lv_style_init(&screen);
    made = true;
  }
  // Applying a theme strips the screen of its styles, local ones included:
  // the column layout that puts the bar above the content went with them, and
  // the content slid up over the bar. Apply it to our screen ourselves (LVGL
  // does it only for a lone empty screen) and put both back after it.
  lv_theme_apply(root);
  lv_obj_remove_style(root, &screen, 0);
  lv_obj_add_style(root, &screen, 0);
  layoutRoot();
  lv_style_set_text_color(&button, kOnAccent);
  lv_style_set_bg_color(&screen, lv_color_hex(skin.background));
  lv_style_set_bg_opa(&screen, LV_OPA_COVER);
  lv_style_set_text_color(&screen, kText);
  lv_obj_report_style_change(&screen);
  lv_obj_report_style_change(&button);
  buttonStyle = &button;
}

const char* t(T key) { return view.texts->tr(key); }

std::string fmt(T key, const std::string& a, const std::string& b = "") {
  char buf[160];
  std::snprintf(buf, sizeof buf, t(key), a.c_str(), b.c_str());
  return buf;
}

lv_color_t colorOf(const std::string& hex) {
  if (hex.size() < 7 || hex[0] != '#') return lv_color_hex(0x808080);
  return lv_color_hex(static_cast<std::uint32_t>(std::strtoul(hex.substr(1, 6).c_str(), nullptr, 16)));
}

void onTap(lv_event_t* e) {
  const Tap* tap = static_cast<const Tap*>(lv_event_get_user_data(e));
  Action a{tap->act, tap->a, tap->b, tap->value, {}};
  if (tap->text != nullptr) {
    const char* txt = lv_textarea_get_text(tap->text);
    std::strncpy(a.text, txt, sizeof a.text - 1);
    if (tap->act == Act::calibrate || tap->act == Act::empty_weight) a.value = static_cast<float>(std::atof(txt));
  }
  if (tap->act == Act::flip) displaySetFlipped(!status.flipped);
  send(a);
}

lv_obj_t* button(lv_obj_t* parent, const char* text, Act act, int a = 0, int b = 0, float value = 0,
                 lv_obj_t* textarea = nullptr) {
  lv_obj_t* btn = lv_btn_create(parent);
  if (buttonStyle != nullptr) lv_obj_add_style(btn, buttonStyle, 0);
  lv_obj_t* label = lv_label_create(btn);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  taps.push_back(Tap{act, a, b, value, textarea});
  lv_obj_add_event_cb(btn, onTap, LV_EVENT_CLICKED, &taps.back());
  return btn;
}

// localButton is a button the screen handles itself, without the worker.
lv_obj_t* localButton(lv_obj_t* parent, const char* text, lv_event_cb_t cb) {
  lv_obj_t* btn = lv_btn_create(parent);
  if (buttonStyle != nullptr) lv_obj_add_style(btn, buttonStyle, 0);
  lv_obj_t* l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, nullptr);
  return btn;
}

// A hidden thank-you, as Android hides its own surprise: seven quick taps on
// the station's line in the settings play the boot animation, then show the
// About page. It is drawn by the screen alone.
bool showAbout = false;
bool aboutAfterBoot = false;
int versionTaps = 0;
std::uint32_t lastVersionTap = 0;

// Calibration is a page of the settings, drawn by the screen alone.
bool showCalibrate = false;

void openCalibrate(lv_event_t*) {
  showCalibrate = true;
  drawnSignature.clear();
}

void closeCalibrate(lv_event_t*) {
  showCalibrate = false;
  drawnSignature.clear();
}

void closeAbout(lv_event_t*) {
  showAbout = false;
  drawnSignature.clear();
}

void tapVersion(lv_event_t*) {
  const std::uint32_t now = millis();
  versionTaps = now - lastVersionTap < 1500 ? versionTaps + 1 : 1;
  lastVersionTap = now;
  if (versionTaps >= 7) {
    versionTaps = 0;
    aboutAfterBoot = true;
    bootBegin();  // uiLoop runs it and then shows the About page
  }
}

lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* font, lv_color_t color) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, text.c_str());
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, color, 0);
  // Long texts wrap at the width of their parent instead of running off the
  // screen. LVGL wraps a label only at a set width: in a column it takes the
  // full width; in a row it keeps its own (a long one is given one there).
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  if (lv_obj_get_style_flex_flow(parent, 0) == LV_FLEX_FLOW_COLUMN) {
    lv_obj_set_width(l, LV_PCT(100));
  } else {
    lv_obj_set_style_max_width(l, LV_PCT(100), 0);
  }
  return l;
}

lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* font = &pss_font_20) {
  return label(parent, text, font, kText);
}

lv_obj_t* row(lv_obj_t* parent) {
  lv_obj_t* r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_gap(r, 8, 0);
  return r;
}

lv_obj_t* swatch(lv_obj_t* parent, const std::string& color, int size = 22) {
  lv_obj_t* s = lv_obj_create(parent);
  lv_obj_remove_style_all(s);
  lv_obj_set_size(s, size, size);
  lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(s, colorOf(color), 0);
  lv_obj_set_style_border_width(s, 1, 0);
  lv_obj_set_style_border_color(s, kMuted, 0);
  return s;
}

void showKeyboard(lv_event_t* e) {
  lv_obj_t* ta = lv_event_get_target(e);
  if (keyboard == nullptr) return;
  lv_keyboard_set_textarea(keyboard, ta);
  lv_keyboard_set_mode(keyboard, static_cast<lv_keyboard_mode_t>(reinterpret_cast<std::intptr_t>(lv_event_get_user_data(e))));
  lv_obj_clear_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
  // The content ends where the keyboard starts, and the field scrolls into
  // what is left, so it stays visible while typing.
  if (content != nullptr) {
    lv_obj_update_layout(keyboard);
    lv_obj_set_height(content, board::height - 44 - lv_obj_get_height(keyboard));
    lv_obj_update_layout(content);
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
  }
}

void hideKeyboard(lv_event_t* e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    if (content != nullptr) lv_obj_set_height(content, board::height - 44);
  }
}

lv_obj_t* textField(lv_obj_t* parent, const std::string& value, const char* placeholder, bool numeric) {
  lv_obj_t* ta = lv_textarea_create(parent);
  lv_textarea_set_one_line(ta, true);
  lv_textarea_set_text(ta, value.c_str());
  lv_textarea_set_placeholder_text(ta, placeholder);
  lv_obj_set_width(ta, 220);
  if (numeric) lv_textarea_set_accepted_chars(ta, "0123456789.");
  lv_obj_add_event_cb(ta, showKeyboard, LV_EVENT_FOCUSED,
                      reinterpret_cast<void*>(static_cast<std::intptr_t>(numeric ? LV_KEYBOARD_MODE_NUMBER
                                                                                 : LV_KEYBOARD_MODE_TEXT_LOWER)));
  return ta;
}

void topBar(const std::string& title, bool backButton) {
  lv_obj_t* bar = lv_obj_create(root);
  lv_obj_remove_style_all(bar);
  lv_obj_set_size(bar, LV_PCT(100), 44);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(bar, kBar, 0);
  lv_obj_set_style_pad_hor(bar, 8, 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(bar, 10, 0);

  if (backButton && showAbout) {
    localButton(bar, LV_SYMBOL_LEFT, closeAbout);
  } else if (backButton && showCalibrate) {
    localButton(bar, LV_SYMBOL_LEFT, closeCalibrate);
  } else if (backButton) {
    button(bar, LV_SYMBOL_LEFT, Act::back);
  }
  lv_obj_t* title_ = label(bar, title);
  lv_obj_set_flex_grow(title_, 1);

  // While the worker is busy, a small spinner in the bar; it covers nothing.
  if (view.busy && view.screen != Screen::writing) {
    lv_obj_t* sp = lv_spinner_create(bar, 1000, 60);
    lv_obj_set_size(sp, 28, 28);
    lv_obj_set_style_arc_width(sp, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 4, LV_PART_INDICATOR);
  }

  std::string net = status.wifi ? LV_SYMBOL_WIFI : LV_SYMBOL_WARNING;
  if (status.wifi && !view.online) net += " " LV_SYMBOL_CLOSE;
  label(bar, net, &pss_font_20, view.online ? kSuccess : kError);
  if (!backButton) button(bar, LV_SYMBOL_SETTINGS, Act::settings);
}

void body(lv_obj_t*& content) {
  content = lv_obj_create(root);
  lv_obj_set_size(content, LV_PCT(100), board::height - 44);
  lv_obj_set_style_border_width(content, 0, 0);
  lv_obj_set_style_radius(content, 0, 0);
  lv_obj_set_style_pad_all(content, 10, 0);
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_gap(content, 8, 0);
}

// The message line at the bottom; a tap dismisses it.
void messageLine(lv_obj_t* content) {
  if (view.message.key == T::count_) return;
  std::string text = view.message.detail.empty() ? t(view.message.key) : fmt(view.message.key, view.message.detail);
  if (std::strstr(t(view.message.key), "%s") == nullptr && !view.message.detail.empty() && view.message.error) {
    text += " (" + view.message.detail + ")";
  }
  lv_obj_t* btn = button(content, "", Act::dismiss);
  lv_obj_set_width(btn, LV_PCT(100));
  lv_obj_set_style_bg_color(btn, view.message.error ? kError : kAccent, 0);
  lv_label_set_text(lv_obj_get_child(btn, 0), text.c_str());
  lv_label_set_long_mode(lv_obj_get_child(btn, 0), LV_LABEL_LONG_WRAP);
  lv_obj_set_width(lv_obj_get_child(btn, 0), LV_PCT(100));
}

void weightBlock(lv_obj_t* content) {
  lv_obj_t* r = row(content);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  weightLabel = label(r, formatGrams(view.grossG) + " g", &pss_font_56);
  steadyLabel = label(r, view.stable ? LV_SYMBOL_OK : "", &pss_font_28, kSuccess);
}

// The start screen: everything in the middle, the weight large, a line on
// what to do, and the two ways on: an existing spool or a new one.
void drawHome(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(c, 14, 0);
  weightBlock(c);
  lv_obj_set_flex_align(lv_obj_get_child(c, -1), LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  std::string line;
  if (!status.scale) {
    line = t(T::home_no_scale);
  } else if (!status.wifi) {
    line = t(T::home_no_wifi);
  } else if (!view.online) {
    line = t(T::home_offline);
  } else if (view.tagPresent && !view.tagRead) {
    line = t(T::home_tag_reading);
  } else {
    line = t(T::home_place_spool);
  }
  lv_obj_t* hint = label(c, line, &pss_font_20, kMuted);
  lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 12, 0);
  for (lv_obj_t* b : {button(r, (std::string(LV_SYMBOL_LIST " ") + t(T::home_choose_spool)).c_str(), Act::choose_spool),
                      button(r, (std::string(LV_SYMBOL_PLUS " ") + t(T::home_create_spool)).c_str(), Act::create_spool)}) {
    lv_obj_set_style_min_height(b, 56, 0);
    lv_obj_set_style_pad_hor(b, 18, 0);
  }
}

// Tiles: equal buttons in a row, an icon over a short text, as on a
// printer's touch screen. n is how many share the row's width.
lv_obj_t* tileRow(lv_obj_t* c) {
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_gap(r, 8, 0);
  return r;
}

lv_obj_t* tileShape(lv_obj_t* btn, const char* icon, const char* text, int n) {
  constexpr int kInner = board::width - 2 * 10;  // content width
  lv_obj_set_size(btn, (kInner - (n - 1) * 8) / n, 84);
  lv_obj_set_style_pad_all(btn, 4, 0);
  lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(btn, 2, 0);
  lv_obj_t* first = lv_obj_get_child(btn, 0);
  if (first != nullptr) lv_obj_del(first);  // the label button() made
  lv_obj_t* i = lv_label_create(btn);
  lv_label_set_text(i, icon);
  lv_obj_set_style_text_font(i, &pss_font_28, 0);
  lv_obj_t* l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, &pss_font_16, 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, LV_PCT(100));
  return btn;
}

lv_obj_t* tile(lv_obj_t* r, const char* icon, const char* text, int n, Act act) {
  return tileShape(button(r, "", act), icon, text, n);
}

lv_obj_t* tileLocal(lv_obj_t* r, const char* icon, const char* text, int n, lv_event_cb_t cb) {
  return tileShape(localButton(r, "", cb), icon, text, n);
}

// markTile shows a switch that is on: a light frame and a tick in the
// corner. Off, the tile looks like any other.
void markTile(lv_obj_t* tile, bool on) {
  if (!on) return;
  lv_obj_set_style_border_width(tile, 3, 0);
  lv_obj_set_style_border_color(tile, kText, 0);
  lv_obj_t* tick = lv_label_create(tile);
  lv_label_set_text(tick, LV_SYMBOL_OK);
  lv_obj_set_style_text_font(tick, &pss_font_16, 0);
  lv_obj_add_flag(tick, LV_OBJ_FLAG_FLOATING);
  lv_obj_align(tick, LV_ALIGN_TOP_RIGHT, 0, 0);
}

// spacer takes the free height, so what follows sits at the bottom.
void spacer(lv_obj_t* c) {
  lv_obj_t* s = lv_obj_create(c);
  lv_obj_remove_style_all(s);
  lv_obj_set_width(s, 1);
  lv_obj_set_flex_grow(s, 1);
}

void drawCalibrate(lv_obj_t* c);

// The spool's details, shown under its name on request: a screen-only
// switch, so it needs no trip to the worker.
bool showDetails = false;

void toggleDetails(lv_event_t*) {
  showDetails = !showDetails;
  drawnSignature.clear();  // draw again on the next loop
}

std::string colourName(const std::string& hex) {
  // #RRGGBBAA as #RRGGBB; the name of the colour is in the material's name.
  return hex.size() >= 7 ? hex.substr(0, 7) : hex;
}

void details(lv_obj_t* c, const SpoolView& s) {
  auto line = [&](T key, const std::string& value) {
    if (value.empty()) return;
    label(c, std::string(t(key)) + ": " + value, &pss_font_20, kMuted);
  };
  line(T::spool_detail_brand, s.brand);
  line(T::spool_detail_type, s.type);
  line(T::spool_detail_colour, colourName(s.color));
  if (s.fullG > 0) line(T::spool_detail_full, formatGrams(s.fullG) + " g");
  if (s.emptyG > 0) line(T::spool_detail_empty, formatGrams(s.emptyG) + " g");
}

void drawSpool(lv_obj_t* c) {
  if (view.spool) {
    const SpoolView& s = *view.spool;
    // The colour stays in front of the name; a long name wraps beside it.
    lv_obj_t* head = row(c);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(head, 10, 0);
    swatch(head, s.color, 30);
    lv_obj_t* name = label(head, s.brand + " " + s.material, &pss_font_28);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);

    // What the spool holds on the left, what the scale says on the right.
    lv_obj_t* mid = row(c);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* info = lv_obj_create(mid);
    lv_obj_remove_style_all(info);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(info, 2, 0);
    lv_obj_set_size(info, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(info, 1);
    label(info, fmt(T::spool_remaining, formatGrams(s.remainingG)), &pss_font_20);
    label(info, "#" + std::to_string(s.id) + (s.location.empty() ? "" : "  · " + s.location), &pss_font_16, kMuted);
    if (!s.tool.empty()) label(info, fmt(T::spool_in_tool, s.toolPrinter, s.tool), &pss_font_16, kMuted);
    if (view.tagPresent && view.tagRead) {
      T key = T::spool_tag_unknown;
      if (view.tagMatch == "link" || view.tagMatch == "instance") key = T::spool_tag_linked;
      else if (view.tagFormat == "blank") key = T::spool_tag_blank;
      else if (view.tagFormat == "foreign") key = T::spool_tag_foreign;
      label(info, std::string(LV_SYMBOL_OK " ") + t(key), &pss_font_16, kMuted);
    }
    lv_obj_t* w = row(mid);
    lv_obj_set_flex_flow(w, LV_FLEX_FLOW_ROW);
    // Room for four digits, "g" and the tick, so a heavy spool does not
    // push the weight under the text beside it.
    lv_obj_set_width(w, 250);
    lv_obj_set_flex_align(w, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    weightLabel = label(w, formatGrams(view.grossG) + " g", &pss_font_56);
    steadyLabel = label(w, view.stable ? LV_SYMBOL_OK : "", &pss_font_28, kSuccess);
    // Their row takes its width from them, so they must not take theirs from it.
    lv_obj_set_style_max_width(weightLabel, LV_COORD_MAX, 0);
    lv_obj_set_style_max_width(steadyLabel, LV_COORD_MAX, 0);

    if (showDetails) details(c, s);
    spacer(c);
    lv_obj_t* r = tileRow(c);
    tile(r, LV_SYMBOL_SAVE, t(T::spool_book), 4, Act::book);
    tile(r, LV_SYMBOL_EDIT, t(T::spool_write_tag), 4, Act::write_tag);
    tile(r, LV_SYMBOL_RIGHT, t(T::spool_assign), 4, Act::choose_slot);
    markTile(tileLocal(r, LV_SYMBOL_LIST, t(T::spool_details), 4, toggleDetails), showDetails);
    return;
  }

  // A tag of a material without a spool here yet.
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  if (!view.tagMaterial.empty()) {
    lv_obj_t* m = label(c, view.tagMaterial, &pss_font_28);
    lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
  }
  weightBlock(c);
  lv_obj_set_flex_align(lv_obj_get_child(c, -1), LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  button(r, (std::string(LV_SYMBOL_LIST " ") + t(T::home_choose_spool)).c_str(), Act::choose_spool);
}

void drawMaterials(lv_obj_t* c) {
  lv_obj_t* r = row(c);
  lv_obj_t* q = textField(r, view.query, t(T::pick_search), false);
  button(r, LV_SYMBOL_REFRESH, Act::search, 0, 0, 0, q);
  button(r, view.inStock ? t(T::pick_in_stock) : t(T::pick_all), Act::toggle_stock);

  if (view.materials.empty() && !view.busy) label(c, t(T::pick_none), &pss_font_20, kMuted);
  for (std::size_t i = 0; i < view.materials.size(); ++i) {
    const MaterialRow& m = view.materials[i];
    lv_obj_t* b = button(c, "", Act::pick_material, static_cast<int>(i));
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_del(lv_obj_get_child(b, 0));
    swatch(b, m.color);
    label(b, m.brand + "  " + m.name, &pss_font_20);
  }
  if (view.materialsNext > 0) button(c, t(T::pick_more), Act::more_materials);
}

void drawSpools(lv_obj_t* c) {
  if (view.material) label(c, view.material->brand + " " + view.material->name, &pss_font_20, kMuted);
  for (std::size_t i = 0; i < view.spools.size(); ++i) {
    const SpoolView& s = view.spools[i];
    std::string text = "#" + std::to_string(s.id) + "  " + fmt(T::spool_remaining, formatGrams(s.remainingG));
    if (!s.location.empty()) text += "  · " + s.location;
    if (s.tagged) text += "  " LV_SYMBOL_OK;
    lv_obj_t* b = button(c, text.c_str(), Act::pick_spool, static_cast<int>(i));
    lv_obj_set_width(b, LV_PCT(100));
  }
  if (view.spoolsNext > 0) button(c, t(T::pick_more), Act::more_spools);
  button(c, (std::string(LV_SYMBOL_PLUS " ") + t(T::pick_add_spool)).c_str(), Act::add_spool);
}

void drawSlots(lv_obj_t* c) {
  if (view.spool && !view.spool->tool.empty()) {
    button(c, (std::string(LV_SYMBOL_UPLOAD " ") + t(T::pick_unassign)).c_str(), Act::take_out);
  }
  for (std::size_t p = 0; p < view.printers.size(); ++p) {
    const PrinterRow& pr = view.printers[p];
    label(c, pr.name, &pss_font_20, kMuted);
    lv_obj_t* r = row(c);
    for (std::size_t i = 0; i < pr.tools.size(); ++i) {
      const ToolRow& tool = pr.tools[i];
      std::string text = tool.label;
      if (tool.spoolId == 0) text += "\n" + std::string(t(T::pick_slot_empty));
      else text += "\n#" + std::to_string(tool.spoolId);
      lv_obj_t* b = button(r, text.c_str(), Act::pick_slot, static_cast<int>(p), static_cast<int>(i));
      if (!tool.color.empty()) lv_obj_set_style_border_color(b, colorOf(tool.color), 0);
      lv_obj_set_style_border_width(b, 3, 0);
    }
  }
}

void drawEmptyWeight(lv_obj_t* c) {
  label(c, t(T::empty_hint), &pss_font_20, kMuted);
  lv_obj_t* r = row(c);
  for (const EmptyWeight& w : view.emptyWeights) {
    button(r, (w.label + "\n" + formatGrams(w.grams) + " g").c_str(), Act::empty_weight, 0, 0, w.grams);
  }
  lv_obj_t* r2 = row(c);
  lv_obj_t* g = textField(r2, "", "g", true);
  button(r2, t(T::ok), Act::empty_weight, 0, 0, 0, g);
}

void drawWriting(lv_obj_t* c) {
  lv_obj_t* sp = lv_spinner_create(c, 1000, 60);
  lv_obj_set_size(sp, 64, 64);
  label(c, t(T::write_keep_tag), &pss_font_28);
  std::string step = t(T::write_planning);
  if (view.writeBlock > 0) {
    step = fmt(T::write_writing, std::to_string(view.writeBlock) + "/" + std::to_string(view.writeBlocks));
  }
  label(c, step, &pss_font_20, kMuted);
}

// A section heading in the settings.
void section(lv_obj_t* c, T key) {
  lv_obj_t* l = label(c, t(key), &pss_font_16, kMuted);
  lv_obj_set_style_pad_top(l, 4, 0);
}

void drawSettings(lv_obj_t* c) {
  if (showCalibrate) {
    drawCalibrate(c);
    return;
  }
  section(c, T::settings_section_scale);
  lv_obj_t* r = tileRow(c);
  tile(r, LV_SYMBOL_DOWN, t(T::settings_tare), 3, Act::tare);
  tileLocal(r, LV_SYMBOL_EDIT, t(T::settings_calibrate), 3, openCalibrate);
  lv_obj_t* autoBook = tile(r, LV_SYMBOL_SAVE, t(T::settings_auto_book), 3, Act::toggle_auto_book);
  markTile(autoBook, status.autoBook);

  section(c, T::settings_section_screen);
  lv_obj_t* r2 = tileRow(c);
  tile(r2, LV_SYMBOL_EYE_OPEN, t(T::settings_look), 3, Act::open_look);
  tile(r2, LV_SYMBOL_LOOP, t(T::settings_rotate), 3, Act::flip);

  section(c, T::settings_section_station);
  lv_obj_t* r3 = tileRow(c);
  tile(r3, LV_SYMBOL_WIFI, t(T::settings_network), 3, Act::open_portal);
  tile(r3, LV_SYMBOL_POWER, t(T::settings_restart), 3, Act::restart);
  if (status.portal) {
    label(c, fmt(T::setup_portal, status.apName), &pss_font_16, kAccentText);
    label(c, fmt(T::setup_portal_pass, status.apPass), &pss_font_16, kAccentText);
  }

  lv_obj_t* station =
      label(c, std::string(t(T::settings_station)) + ": " + status.stationId + "  (" + status.version + ")",
            &pss_font_16, kMuted);
  lv_obj_add_flag(station, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(station, tapVersion, LV_EVENT_CLICKED, nullptr);
  label(c, std::string(t(T::settings_server)) + ": " + (status.server.empty() ? "-" : status.server), &pss_font_16,
        kMuted);
  if (!status.tlsSeen.empty()) label(c, fmt(T::settings_cert, status.tlsSeen), &pss_font_16, kMuted);
}

// Calibration in two steps, with the live weight between them.
void drawCalibrate(lv_obj_t* c) {
  lv_obj_t* r0 = row(c);
  lv_obj_set_flex_align(r0, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* s1 = label(r0, t(T::calib_step1), &pss_font_20);
  lv_obj_set_width(s1, LV_PCT(62));
  button(r0, (std::string(LV_SYMBOL_DOWN " ") + t(T::settings_tare)).c_str(), Act::tare);
  weightBlock(c);
  lv_obj_set_flex_align(lv_obj_get_child(c, -1), LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  label(c, t(T::calib_step2), &pss_font_20);
  lv_obj_t* r2 = row(c);
  lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* g = textField(r2, "", "g", true);
  button(r2, (std::string(LV_SYMBOL_OK " ") + t(T::settings_calibrate)).c_str(), Act::calibrate, 0, 0, 0, g);
}

void drawAbout(lv_obj_t* c) {
  label(c, "PCL Spool Station", &pss_font_28);
  label(c, fmt(T::about_version, status.version), &pss_font_20, kMuted);
  label(c, t(T::about_76cb), &pss_font_20);
  label(c, t(T::about_prusa), &pss_font_20);
  label(c, t(T::about_independent), &pss_font_16, kMuted);
}

void drawSetup(lv_obj_t* c) {
  label(c, t(T::setup_title), &pss_font_28);
  label(c, fmt(T::setup_portal, status.apName), &pss_font_20);
  label(c, fmt(T::setup_portal_pass, status.apPass), &pss_font_28, kAccentText);
  label(c, status.stationId, &pss_font_16, kMuted);
  lv_obj_t* r = row(c);
  button(r, (std::string(LV_SYMBOL_EYE_OPEN " ") + t(T::settings_look)).c_str(), Act::open_look);
}

// drawPairing shows the code to enter on the page, or, when the server holds
// another key for this station, how to pair it again.
void drawPairing(lv_obj_t* c) {
  if (view.pairing == PairState::refused) {
    label(c, t(T::pair_refused), &pss_font_20);
    lv_obj_t* r = row(c);
    button(r, (std::string(LV_SYMBOL_REFRESH " ") + t(T::pair_reset)).c_str(), Act::reset_pairing);
    return;
  }
  label(c, t(T::pair_hint), &pss_font_20);
  label(c, status.pairCode, &pss_font_56, kAccentText);
  label(c, status.stationId, &pss_font_16, kMuted);
}

// A choice button: the current one is outlined.
lv_obj_t* choice(lv_obj_t* parent, const std::string& text, bool current, Act act, int index) {
  lv_obj_t* b = button(parent, ((current ? LV_SYMBOL_OK " " : "") + text).c_str(), act, index);
  if (current) {
    lv_obj_set_style_border_width(b, 3, 0);
    lv_obj_set_style_border_color(b, kText, 0);
  }
  return b;
}

void drawLook(lv_obj_t* c) {
  if (view.lookOffline) label(c, t(T::look_offline), &pss_font_16, kMuted);

  label(c, t(T::settings_language), &pss_font_20, kMuted);
  lv_obj_t* r = row(c);
  for (std::size_t i = 0; i < view.languages.size(); ++i) {
    const AssetInfo& l = view.languages[i];
    choice(r, l.name.empty() ? l.id : l.name, l.id == view.texts->code(), Act::pick_lang, static_cast<int>(i));
  }

  label(c, t(T::look_skin), &pss_font_20, kMuted);
  lv_obj_t* r2 = row(c);
  for (std::size_t i = 0; i < view.skins.size(); ++i) {
    const AssetInfo& s = view.skins[i];
    choice(r2, s.name.empty() ? s.id : s.name, s.id == view.skin.id, Act::pick_skin, static_cast<int>(i));
  }
}

const char* titleOf(Screen s) {
  switch (s) {
    case Screen::materials: return t(T::pick_material);
    case Screen::spools: return t(T::pick_spool);
    case Screen::slots: return t(T::pick_slot);
    case Screen::empty_weight: return t(T::empty_title);
    case Screen::writing: return t(T::write_title);
    case Screen::settings: return t(T::settings_title);
    case Screen::look: return t(T::settings_look);
    case Screen::pairing: return t(T::pair_title);
    default: return nullptr;
  }
}

// signature is everything a screen shows except the live weight, so a weight
// change updates two labels instead of redrawing the screen.
std::string signature() {
  std::string s = std::to_string(static_cast<int>(view.screen)) + "|" + view.texts->code() +
                  std::to_string(reinterpret_cast<std::uintptr_t>(view.texts.get())) + view.skin.id +
                  std::to_string(view.skin.accent) + std::to_string(view.languages.size()) +
                  std::to_string(view.skins.size()) + std::to_string(view.lookOffline) +
                  "|" + std::to_string(view.online) + std::to_string(status.wifi) + std::to_string(status.portal) + "|" + view.stationName + "|" +
                  view.tagUid + view.tagFormat + view.tagMatch + std::to_string(view.tagRead) + "|" +
                  std::to_string(view.busy) + std::to_string(static_cast<int>(view.message.key)) +
                  view.message.detail + "|" + std::to_string(view.writeBlock) + "|" + view.query +
                  std::to_string(view.inStock) + std::to_string(view.materials.size()) +
                  std::to_string(view.spools.size()) + std::to_string(view.printers.size()) + "|" +
                  std::to_string(static_cast<int>(view.pairing)) + status.pairCode + status.tlsSeen +
                  (showDetails ? "|d" : "") + (showAbout ? "|a" : "") + (showCalibrate ? "|c" : "") + (status.autoBook ? "|b" : "");
  if (view.spool) {
    s += "|" + std::to_string(view.spool->id) + formatGrams(view.spool->remainingG) + view.spool->tool +
         std::to_string(view.spool->tagged);
  }
  return s;
}

void redraw() {
  applySkin(view.skin);
  taps.clear();
  lv_obj_clean(root);
  weightLabel = nullptr;
  steadyLabel = nullptr;

  // The setup screen stands in for home and pairing while there is no server yet.
  const bool setup = !status.wifi && status.portal && status.server.empty() &&
                     (view.screen == Screen::home || view.screen == Screen::pairing);
  // The About page lives only on the settings screen.
  if (view.screen != Screen::settings) {
    showAbout = false;
    showCalibrate = false;
  }
  const char* title = showAbout       ? t(T::settings_about)
                      : showCalibrate ? t(T::settings_calibrate)
                                      : titleOf(view.screen);
  topBar(setup ? t(T::setup_title)
               : title != nullptr ? title
                                  : (view.stationName.empty() ? t(T::home_title) : view.stationName.c_str()),
         // Home and pairing are start screens: they offer the settings, not "back".
         view.screen != Screen::home && view.screen != Screen::pairing && !setup);

  lv_obj_t* c = nullptr;
  body(c);
  content = c;
  messageLine(c);

  if (setup) {
    drawSetup(c);
  } else {
    switch (view.screen) {
      case Screen::home: drawHome(c); break;
      case Screen::spool: drawSpool(c); break;
      case Screen::materials: drawMaterials(c); break;
      case Screen::spools: drawSpools(c); break;
      case Screen::slots: drawSlots(c); break;
      case Screen::empty_weight: drawEmptyWeight(c); break;
      case Screen::writing: drawWriting(c); break;
      case Screen::settings:
        if (showAbout) {
          drawAbout(c);
        } else {
          drawSettings(c);
        }
        break;
      case Screen::look: drawLook(c); break;
      case Screen::setup: drawSetup(c); break;
      case Screen::pairing: drawPairing(c); break;
    }
  }

  keyboard = lv_keyboard_create(root);
  // The keyboard lies over the lower half instead of joining the column.
  lv_obj_add_flag(keyboard, LV_OBJ_FLAG_FLOATING);
  lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(keyboard, hideKeyboard, LV_EVENT_ALL, nullptr);
}

}  // namespace

namespace {

// The screen saver: after kSaverAfterMs without a touch, a weight change or
// a tag, the boot picture, dimmed and moving now and then; kDarkAfterMs later
// the backlight goes off. A touch, a weight or a tag wakes the screen; that
// first touch only wakes it.
constexpr std::uint32_t kSaverAfterMs = 5 * 60 * 1000;
constexpr std::uint32_t kDarkAfterMs = 15 * 1000;
constexpr float kWakeByG = 3.0F;

float awakeG = 0;
bool awakeTag = false;
std::uint32_t saverSince = 0;
bool dark = false;

void saver(std::uint32_t now) {
  if (std::fabs(view.grossG - awakeG) >= kWakeByG || view.tagPresent != awakeTag) {
    awakeG = view.grossG;
    awakeTag = view.tagPresent;
    lv_disp_trig_activity(nullptr);
  }
  const std::uint32_t idle = lv_disp_get_inactive_time(nullptr);
  if (!saverOn()) {
    if (idle < kSaverAfterMs) return;
    if (keyboard != nullptr) lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    saverShow(view.grossG);
    displaySetBrightness(static_cast<std::uint8_t>(std::max(10, status.brightness / 5)));
    saverSince = now;
    dark = false;
    return;
  }
  if (idle < 1000) {
    saverHide(root);
    displaySetBrightness(status.brightness);
    return;
  }
  saverTick(view.grossG, now);
  if (!dark && now - saverSince >= kDarkAfterMs) {
    displaySetBrightness(0);
    dark = true;
  }
}

}  // namespace

void uiBegin() {
  // While the boot screen is on show, the screens are drawn on a screen of
  // their own that is loaded when the boot screen is done.
  root = bootRunning() ? lv_obj_create(nullptr) : lv_scr_act();
  layoutRoot();
  applySkin(view.skin);
}

void uiLoop() {
  const bool fresh = snapshot(seen, view, status);
  if (fresh) seen = view.revision;
  // A switch of the screen's own (details, About) clears drawnSignature
  // from its callback; the redraw happens here, outside the callback.
  if (fresh || drawnSignature.empty()) {
    const std::string sig = signature();
    if (sig != drawnSignature) {
      drawnSignature = sig;
      redraw();
    } else if (weightLabel != nullptr) {
      lv_label_set_text(weightLabel, (formatGrams(view.grossG) + " g").c_str());
      if (steadyLabel != nullptr) lv_label_set_text(steadyLabel, view.stable ? LV_SYMBOL_OK : "");
    }
  }
  if (bootRunning() && bootTick(status.wifi, status.portal, view.online, millis())) {
    lv_scr_load(root);
    bootEnd();
    if (aboutAfterBoot) {
      aboutAfterBoot = false;
      showAbout = true;
      drawnSignature.clear();
    }
  }
  if (!bootRunning()) saver(millis());
  lv_timer_handler();
}

}  // namespace pss
