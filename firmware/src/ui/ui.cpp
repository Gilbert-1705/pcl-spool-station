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
lv_obj_t* content = nullptr;  // the area below the bar
constexpr int kBarH = 42;     // height of the bar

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
  } else if (lv_obj_get_style_width(parent, 0) != LV_SIZE_CONTENT) {
    // A parent that takes its width from its children cannot give one back.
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
    lv_obj_set_height(content, board::height - kBarH - lv_obj_get_height(keyboard));
    lv_obj_update_layout(content);
    lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF);
  }
}

void hideKeyboard(lv_event_t* e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    if (content != nullptr) lv_obj_set_height(content, board::height - kBarH);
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

// Forward: the pages and their state, used by the bar.
// ---- Pages the screen keeps for itself ----
// The settings' groups, the calibration steps, the confirmation before a
// weight is saved and the hidden About page are drawn by the screen alone,
// on top of the worker's screens; they need no trip to the worker.
enum class UiPage : std::uint8_t {
  none,
  scale,
  emptySpool,
  saving,
  display,
  connection,
  system,
  calib1,
  calib2,
  calibDone,
  about,
  book,
  restart,
  update,  // the confirmation before a firmware update, from home
};
UiPage page = UiPage::none;

void go(UiPage p) {
  page = p;
  drawnSignature.clear();  // redraw on the next loop, outside the callback
}

void onGo(lv_event_t* e) { go(static_cast<UiPage>(reinterpret_cast<std::intptr_t>(lv_event_get_user_data(e)))); }

// parentOf is where "back" leads from a page.
UiPage parentOf(UiPage p) {
  switch (p) {
    case UiPage::calib1:
    case UiPage::calib2:
    case UiPage::calibDone:
    case UiPage::emptySpool: return UiPage::scale;
    case UiPage::about:
    case UiPage::restart: return UiPage::system;
    default: return UiPage::none;
  }
}

void onBack(lv_event_t*) { go(parentOf(page)); }

lv_obj_t* pageButton(lv_obj_t* parent, const char* text, UiPage p) {
  lv_obj_t* btn = lv_btn_create(parent);
  if (buttonStyle != nullptr) lv_obj_add_style(btn, buttonStyle, 0);
  lv_obj_t* l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  lv_obj_add_event_cb(btn, onGo, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<std::intptr_t>(p)));
  return btn;
}

// A hidden thank-you, as Android hides its own surprise: seven quick taps on
// the version in System play the boot animation, then show the About page.
bool aboutAfterBoot = false;
int versionTaps = 0;
std::uint32_t lastVersionTap = 0;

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

void topBar(const std::string& title, bool backButton) {
  lv_obj_t* bar = lv_obj_create(root);
  lv_obj_remove_style_all(bar);
  lv_obj_set_size(bar, LV_PCT(100), kBarH);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(bar, kBar, 0);
  lv_obj_set_style_pad_hor(bar, 6, 0);
  lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(bar, 10, 0);

  // Back: a page of the screen's own goes to the page above it, a screen of
  // the worker goes where the worker says.
  if (backButton) {
    lv_obj_t* back = page != UiPage::none ? localButton(bar, LV_SYMBOL_LEFT, onBack) : button(bar, LV_SYMBOL_LEFT, Act::back);
    lv_obj_set_size(back, 48, 36);
  }
  lv_obj_t* title_ = label(bar, title, &pss_font_20);
  lv_label_set_long_mode(title_, LV_LABEL_LONG_DOT);
  lv_obj_set_width(title_, 0);
  lv_obj_set_flex_grow(title_, 1);

  // While the worker is busy, a small spinner in the bar; it covers nothing.
  if (view.busy && view.screen != Screen::writing) {
    lv_obj_t* sp = lv_spinner_create(bar, 1000, 60);
    lv_obj_set_size(sp, 24, 24);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_width(sp, 3, LV_PART_INDICATOR);
  }

  // A tag on the reader: dim while it is read, in the accent once it is.
  if (view.tagPresent) label(bar, PSS_SYMBOL_TAG, &pss_font_20, view.tagRead ? kAccent : kMuted);

  std::string net = status.wifi ? LV_SYMBOL_WIFI : LV_SYMBOL_WARNING;
  if (status.wifi && !view.online) net += " " LV_SYMBOL_CLOSE;
  label(bar, net, &pss_font_20, view.online ? kSuccess : kError);
  // No way out of a running update: it ends in a restart or a message.
  if (!backButton && view.updatePercent < 0) {
    lv_obj_t* gear = button(bar, LV_SYMBOL_SETTINGS, Act::settings);
    lv_obj_set_size(gear, 48, 36);
  }
}

void body(lv_obj_t*& content) {
  content = lv_obj_create(root);
  lv_obj_set_size(content, LV_PCT(100), board::height - kBarH);
  lv_obj_set_style_border_width(content, 0, 0);
  lv_obj_set_style_radius(content, 0, 0);
  lv_obj_set_style_pad_all(content, 10, 0);
  lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_gap(content, 8, 0);
}

// ---- Components ----

// The steady mark beside a weight: a tick when the scale is still, a quiet
// "~" while it is still measuring.
const char* steadyText() {
  if (view.grossG == 0) return "";
  return view.stable ? LV_SYMBOL_OK : "~";
}

void styleSteady(lv_obj_t* l) { lv_obj_set_style_text_color(l, view.stable ? kSuccess : kMuted, 0); }

// weightDisplay is the weight in its large font with the steady mark. The
// loop updates both labels without drawing the screen again.
lv_obj_t* weightDisplay(lv_obj_t* parent, const lv_font_t* font, bool centred) {
  lv_obj_t* r = row(parent);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  // A row sized by its children is laid out from the start: LVGL measures
  // such a row wrongly when its children are pushed to the end.
  if (!centred) lv_obj_set_width(r, LV_SIZE_CONTENT);
  lv_obj_set_flex_align(r, centred ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_gap(r, 6, 0);
  weightLabel = label(r, formatGrams(view.grossG) + " g", font);
  steadyLabel = label(r, steadyText(), &pss_font_28, kSuccess);
  styleSteady(steadyLabel);
  lv_obj_set_style_max_width(weightLabel, LV_COORD_MAX, 0);
  lv_obj_set_style_max_width(steadyLabel, LV_COORD_MAX, 0);
  return r;
}

// Primary actions are filled in the accent colour, secondary ones outlined.
void secondary(lv_obj_t* btn) {
  lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(btn, 2, 0);
  lv_obj_set_style_border_color(btn, kAccent, 0);
  lv_obj_set_style_text_color(btn, kAccentText, 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);
}

void actionSize(lv_obj_t* btn) {
  lv_obj_set_style_min_height(btn, 56, 0);
  lv_obj_set_style_pad_hor(btn, 18, 0);
}

// cardShape turns a button into a list card: something on the left (a
// colour or an icon), a title with a line under it, and a chevron.
lv_obj_t* cardShape(lv_obj_t* btn, const std::string& colour, const char* icon, const std::string& title,
                    const std::string& sub, bool chevron, bool current) {
  lv_obj_t* first = lv_obj_get_child(btn, 0);
  if (first != nullptr) lv_obj_del(first);  // the label button() made
  lv_obj_set_width(btn, LV_PCT(100));
  lv_obj_set_height(btn, LV_SIZE_CONTENT);
  lv_obj_set_style_min_height(btn, 54, 0);
  lv_obj_set_style_bg_color(btn, kBar, 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(btn, kText, 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);
  lv_obj_set_style_radius(btn, 8, 0);
  lv_obj_set_style_pad_hor(btn, 12, 0);
  lv_obj_set_style_pad_ver(btn, 6, 0);
  lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(btn, 12, 0);
  if (current) {
    lv_obj_set_style_border_width(btn, 2, 0);
    lv_obj_set_style_border_color(btn, kAccent, 0);
  }
  if (!colour.empty()) {
    swatch(btn, colour, 26);
  } else if (icon != nullptr) {
    lv_obj_t* i = lv_label_create(btn);
    lv_label_set_text(i, icon);
    lv_obj_set_style_text_font(i, &pss_font_20, 0);
    lv_obj_set_style_text_color(i, kAccentText, 0);
    lv_obj_set_width(i, 26);
    lv_obj_set_style_text_align(i, LV_TEXT_ALIGN_CENTER, 0);
  }
  lv_obj_t* col = lv_obj_create(btn);
  lv_obj_remove_style_all(col);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_gap(col, 1, 0);
  lv_obj_set_size(col, 0, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE);
  label(col, title, &pss_font_20, kText);
  if (!sub.empty()) label(col, sub, &pss_font_16, kMuted);
  if (chevron) label(btn, LV_SYMBOL_RIGHT, &pss_font_16, kMuted);
  return btn;
}

lv_obj_t* card(lv_obj_t* c, const std::string& colour, const char* icon, const std::string& title,
               const std::string& sub, Act act, int a = 0, int b = 0, bool current = false) {
  return cardShape(button(c, "", act, a, b), colour, icon, title, sub, true, current);
}

lv_obj_t* pageCard(lv_obj_t* c, const char* icon, const std::string& title, const std::string& sub, UiPage p) {
  return cardShape(pageButton(c, "", p), "", icon, title, sub, true, false);
}

// infoRow is a line of the settings or details that only informs: the name
// on the left, the value on the right.
lv_obj_t* infoRow(lv_obj_t* c, const std::string& name, const std::string& value) {
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_ver(r, 4, 0);
  lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(r, 1, 0);
  lv_obj_set_style_border_color(r, kBar, 0);
  lv_obj_t* n = label(r, name, &pss_font_16, kMuted);
  lv_obj_set_style_max_width(n, LV_PCT(45), 0);
  lv_obj_t* v = label(r, value, &pss_font_16, kText);
  lv_obj_set_style_max_width(v, LV_PCT(55), 0);
  lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
  return r;
}

// A switch shown on a card: the card is what is tapped, the switch shows
// the state.
void switchOn(lv_obj_t* cardBtn, bool on) {
  lv_obj_t* chevron = lv_obj_get_child(cardBtn, -1);
  if (chevron != nullptr) lv_obj_del(chevron);
  lv_obj_t* sw = lv_switch_create(cardBtn);
  lv_obj_set_size(sw, 50, 26);
  lv_obj_clear_flag(sw, LV_OBJ_FLAG_CLICKABLE);
  if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
}

// Tiles: equal buttons in a row, an icon over a short text, as on a
// printer's touch screen. n is how many share the row's width.
lv_obj_t* tileRow(lv_obj_t* c) {
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_gap(r, 8, 0);
  return r;
}

lv_obj_t* tileShape(lv_obj_t* btn, const char* icon, const char* text, int n) {
  constexpr int kInner = board::width - 2 * 10;  // content width
  lv_obj_set_size(btn, (kInner - (n - 1) * 8) / n, 58);
  lv_obj_set_style_pad_all(btn, 4, 0);
  lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(btn, 2, 0);
  lv_obj_t* first = lv_obj_get_child(btn, 0);
  if (first != nullptr) lv_obj_del(first);  // the label button() made
  lv_obj_t* i = lv_label_create(btn);
  lv_label_set_text(i, icon);
  lv_obj_set_style_text_font(i, &pss_font_20, 0);
  lv_obj_t* l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, &pss_font_16, 0);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
  lv_obj_set_width(l, LV_PCT(100));
  return btn;
}

lv_obj_t* tile(lv_obj_t* r, const char* icon, const char* text, int n, Act act) {
  return tileShape(button(r, "", act), icon, text, n);
}

lv_obj_t* tileLocal(lv_obj_t* r, const char* icon, const char* text, int n, lv_event_cb_t cb, void* data = nullptr) {
  lv_obj_t* b = localButton(r, "", cb);
  lv_obj_set_user_data(b, data);
  if (data != nullptr) {
    lv_obj_remove_event_cb(b, cb);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
  }
  return tileShape(b, icon, text, n);
}

// The message as a toast at the bottom of the screen: tapped, it goes;
// a message that is no error goes by itself after a few seconds (uiLoop).
void toast() {
  if (view.message.key == T::count_) return;
  std::string text = view.message.detail.empty() ? t(view.message.key) : fmt(view.message.key, view.message.detail);
  if (std::strstr(t(view.message.key), "%s") == nullptr && !view.message.detail.empty() && view.message.error) {
    text += " (" + view.message.detail + ")";
  }
  lv_obj_t* btn = button(root, "", Act::dismiss);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_FLOATING);
  lv_obj_set_width(btn, board::width - 40);
  lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -10);
  lv_obj_set_style_bg_color(btn, view.message.error ? kError : kAccent, 0);
  lv_obj_set_style_text_color(btn, view.message.error ? lv_color_white() : kOnAccent, 0);
  lv_obj_set_style_shadow_width(btn, 16, 0);
  lv_obj_set_style_shadow_opa(btn, LV_OPA_50, 0);
  lv_obj_t* l = lv_obj_get_child(btn, 0);
  lv_label_set_text(l, ((view.message.error ? LV_SYMBOL_WARNING "  " : LV_SYMBOL_OK "  ") + text).c_str());
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_width(l, LV_PCT(100));
  lv_obj_set_style_text_font(l, &pss_font_16, 0);
}

// spacer takes the free height, so what follows sits at the bottom.
void spacer(lv_obj_t* c) {
  lv_obj_t* s = lv_obj_create(c);
  lv_obj_remove_style_all(s);
  lv_obj_set_width(s, 1);
  lv_obj_set_flex_grow(s, 1);
}

std::string colourHex(const std::string& hex) { return hex.size() >= 7 ? hex.substr(0, 7) : hex; }

// ---- Start ----

// The start screen: the weight large in the middle, a line on what to do,
// and the two ways on: an existing spool or a new one.
void drawHome(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(c, 12, 0);
  weightDisplay(c, &pss_font_56, true);
  std::string line;
  if (!status.scale) {
    line = t(T::home_no_scale);
  } else if (!status.wifi) {
    line = t(T::home_no_wifi);
  } else if (!view.online) {
    line = t(T::home_offline);
  } else if (view.tagPresent && !view.tagRead) {
    line = t(T::home_tag_reading);
  } else if (!view.stable && view.grossG > 0) {
    line = t(T::spool_measuring);
  } else {
    line = t(T::home_place_spool);
  }
  lv_obj_t* hint = label(c, line, &pss_font_20, kMuted);
  lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 12, 0);
  actionSize(button(r, (std::string(LV_SYMBOL_LIST " ") + t(T::home_choose_spool)).c_str(), Act::choose_spool));
  lv_obj_t* add = button(r, (std::string(LV_SYMBOL_PLUS " ") + t(T::home_create_spool)).c_str(), Act::create_spool);
  actionSize(add);
  secondary(add);
  if (view.update) {
    // An update the station takes: offered here, installed only after a tap.
    lv_obj_t* up = pageButton(c, (std::string(LV_SYMBOL_DOWNLOAD " ") + fmt(T::update_banner, view.update->version)).c_str(),
                              UiPage::update);
    secondary(up);
  }
}

// ---- Choosing a spool ----

void drawMaterials(lv_obj_t* c) {
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* q = textField(r, view.query, t(T::pick_search), false);
  lv_obj_set_width(q, 0);
  lv_obj_set_flex_grow(q, 1);
  lv_obj_t* go = button(r, LV_SYMBOL_RIGHT, Act::search, 0, 0, 0, q);
  lv_obj_set_size(go, 48, 48);
  lv_obj_t* stock = button(r, view.inStock ? t(T::pick_in_stock) : t(T::pick_all), Act::toggle_stock);
  lv_obj_set_height(stock, 48);
  secondary(stock);

  if (view.materials.empty() && !view.busy) label(c, t(T::pick_none), &pss_font_20, kMuted);
  for (std::size_t i = 0; i < view.materials.size(); ++i) {
    const MaterialRow& m = view.materials[i];
    std::string sub = m.type;
    if (m.spools > 0) sub += (sub.empty() ? "" : "  · ") + fmt(T::pick_spools_count, std::to_string(m.spools));
    card(c, m.color.empty() ? "#808080" : m.color, nullptr, m.brand + " " + m.name, sub, Act::pick_material,
         static_cast<int>(i));
  }
  if (view.materialsNext > 0) secondary(button(c, t(T::pick_more), Act::more_materials));
}

void drawSpools(lv_obj_t* c) {
  if (view.material) {
    label(c, view.material->brand + " " + view.material->name, &pss_font_20, kText);
  }
  const std::int64_t current = view.spool ? view.spool->id : 0;
  for (std::size_t i = 0; i < view.spools.size(); ++i) {
    const SpoolView& s = view.spools[i];
    std::string sub = "#" + std::to_string(s.id);
    if (!s.location.empty()) sub += "  · " + s.location;
    if (s.tagged) sub += "  · " LV_SYMBOL_OK " Tag";
    if (!s.tool.empty()) sub += "  · " + s.toolPrinter + " " + s.tool;
    card(c, s.color, nullptr, fmt(T::spool_remaining, formatGrams(s.remainingG)), sub, Act::pick_spool,
         static_cast<int>(i), 0, s.id == current);
  }
  if (view.spoolsNext > 0) secondary(button(c, t(T::pick_more), Act::more_spools));
  lv_obj_t* add = button(c, (std::string(LV_SYMBOL_PLUS " ") + t(T::pick_add_spool)).c_str(), Act::add_spool);
  actionSize(add);
  secondary(add);
}

// ---- A spool ----

// The spool's header sits over its scrolling information and shrinks as
// that scrolls: full, it shows the name, what is left, the weight on the
// scale and how full the spool is; compact, the name and what is left.
constexpr int kHeadFull = 116;
constexpr int kHeadCompact = 50;
lv_obj_t* head = nullptr;
lv_obj_t* headMore = nullptr;  // what fades out as the header shrinks

void onDetailScroll(lv_event_t* e) {
  if (head == nullptr) return;
  lv_obj_t* area = lv_event_get_target(e);
  const int y = static_cast<int>(lv_obj_get_scroll_y(area));
  const int h = std::max(kHeadCompact, std::min(kHeadFull, kHeadFull - y));
  lv_obj_set_height(head, h);
  const int span = kHeadFull - kHeadCompact;
  const int opa = std::max(0, std::min(255, (h - kHeadCompact) * 255 / span));
  if (headMore != nullptr) lv_obj_set_style_opa(headMore, static_cast<lv_opa_t>(opa), 0);
}

void scrollToInfo(lv_event_t* e) {
  lv_obj_t* target = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
  if (target != nullptr) lv_obj_scroll_to_view_recursive(target, LV_ANIM_ON);
}

// How full the spool is: what is left of the filament it held when new
// (full gross weight minus the empty spool, as Materials keeps them).
int fillPercent(const SpoolView& s) {
  const float total = s.emptyG > 0 && s.fullG > s.emptyG ? s.fullG - s.emptyG : 0.0F;
  if (total <= 0) return -1;
  const float pct = 100.0F * s.remainingG / total;
  return static_cast<int>(std::max(0.0F, std::min(100.0F, pct)) + 0.5F);
}

void drawSpoolHeader(lv_obj_t* body, const SpoolView& s) {
  head = lv_obj_create(body);
  lv_obj_remove_style_all(head);
  lv_obj_add_flag(head, LV_OBJ_FLAG_FLOATING);
  lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(head, LV_PCT(100), kHeadFull);
  lv_obj_set_pos(head, 0, 0);
  lv_obj_set_style_bg_color(head, lv_obj_get_style_bg_color(body, 0), 0);
  lv_obj_set_style_bg_opa(head, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(head, 10, 0);
  lv_obj_set_style_pad_top(head, 6, 0);
  lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
  lv_obj_set_style_border_width(head, 1, 0);
  lv_obj_set_style_border_color(head, kBar, 0);
  lv_obj_set_flex_flow(head, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_gap(head, 4, 0);

  // Always: colour, name, what is left.
  lv_obj_t* top = row(head);
  lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(top, 10, 0);
  swatch(top, s.color, 26);
  lv_obj_t* name = label(top, s.brand + " " + s.material, &pss_font_20);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  lv_obj_set_width(name, 0);
  lv_obj_set_flex_grow(name, 1);
  lv_obj_t* left = label(top, formatGrams(s.remainingG) + " g", &pss_font_28, kAccentText);
  lv_obj_set_style_max_width(left, LV_COORD_MAX, 0);

  // Full only: what that number is, the scale, how full.
  headMore = lv_obj_create(head);
  lv_obj_remove_style_all(headMore);
  lv_obj_set_size(headMore, LV_PCT(100), LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(headMore, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_gap(headMore, 4, 0);
  lv_obj_t* line = row(headMore);
  lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  label(line, t(T::spool_filament_left), &pss_font_16, kMuted);
  lv_obj_t* scale = row(line);
  lv_obj_set_flex_flow(scale, LV_FLEX_FLOW_ROW);
  lv_obj_set_width(scale, LV_SIZE_CONTENT);
  lv_obj_set_flex_align(scale, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_gap(scale, 6, 0);
  label(scale, t(T::spool_on_scale_short), &pss_font_16, kMuted);
  weightLabel = label(scale, formatGrams(view.grossG) + " g", &pss_font_28);
  steadyLabel = label(scale, steadyText(), &pss_font_20, kSuccess);
  styleSteady(steadyLabel);
  lv_obj_set_style_max_width(weightLabel, LV_COORD_MAX, 0);
  lv_obj_set_style_max_width(steadyLabel, LV_COORD_MAX, 0);

  const int pct = fillPercent(s);
  if (pct >= 0) {
    lv_obj_t* bar = row(headMore);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(bar, 10, 0);
    lv_obj_t* b = lv_bar_create(bar);
    lv_obj_set_size(b, 0, 8);
    lv_obj_set_flex_grow(b, 1);
    lv_bar_set_range(b, 0, 100);
    lv_bar_set_value(b, pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(b, kBar, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, kAccent, LV_PART_INDICATOR);
    label(bar, std::to_string(pct) + " %", &pss_font_16, kMuted);
  }
}

void drawSpoolInfo(lv_obj_t* area, const SpoolView& s) {
  lv_obj_t* first = nullptr;
  auto line = [&](T key, const std::string& value) {
    lv_obj_t* r = infoRow(area, t(key), value.empty() ? "-" : value);
    if (first == nullptr) first = r;
  };
  line(T::spool_detail_brand, s.brand);
  line(T::spool_detail_type, s.type);
  line(T::spool_detail_colour, colourHex(s.color));
  line(T::spool_detail_location, s.location);
  line(T::spool_detail_empty, s.emptyG > 0 ? formatGrams(s.emptyG) + " g" : "");
  line(T::spool_detail_original, s.fullG > s.emptyG && s.emptyG > 0 ? formatGrams(s.fullG - s.emptyG) + " g" : "");
  line(T::spool_detail_id, "#" + std::to_string(s.id));
  line(T::spool_detail_last, view.bookedG >= 0 ? formatGrams(view.bookedG) + " g" : "");
  line(T::spool_detail_printer, s.tool.empty() ? "" : s.toolPrinter + " " + s.tool);
  if (view.tagPresent && view.tagRead) {
    T key = T::spool_tag_unknown;
    if (view.tagMatch == "link" || view.tagMatch == "instance") key = T::spool_tag_linked;
    else if (view.tagFormat == "blank") key = T::spool_tag_blank;
    else if (view.tagFormat == "foreign") key = T::spool_tag_foreign;
    line(T::spool_detail_tag, t(key));
  }
}

void drawSpool(lv_obj_t* c) {
  if (!view.spool) {
    // A tag of a material without a spool here yet.
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (!view.tagMaterial.empty()) {
      lv_obj_t* m = label(c, view.tagMaterial, &pss_font_28);
      lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_CENTER, 0);
    }
    weightDisplay(c, &pss_font_56, true);
    lv_obj_t* r = row(c);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    actionSize(button(r, (std::string(LV_SYMBOL_LIST " ") + t(T::home_choose_spool)).c_str(), Act::choose_spool));
    return;
  }
  const SpoolView& s = *view.spool;

  // One scrolling area under a header that floats over it: no nested
  // scrolling, and the header's height never moves what scrolls.
  lv_obj_set_style_pad_all(c, 0, 0);
  lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t* area = lv_obj_create(c);
  lv_obj_remove_style_all(area);
  lv_obj_set_size(area, LV_PCT(100), LV_PCT(100));
  lv_obj_set_flex_flow(area, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_hor(area, 10, 0);
  lv_obj_set_style_pad_bottom(area, 10, 0);
  lv_obj_set_style_pad_top(area, kHeadFull + 8, 0);
  lv_obj_set_style_pad_gap(area, 6, 0);
  lv_obj_set_scrollbar_mode(area, LV_SCROLLBAR_MODE_ACTIVE);
  lv_obj_add_event_cb(area, onDetailScroll, LV_EVENT_SCROLL, nullptr);

  lv_obj_t* r = tileRow(area);
  tileLocal(r, LV_SYMBOL_SAVE, t(T::tile_save), 4, onGo, reinterpret_cast<void*>(static_cast<std::intptr_t>(UiPage::book)));
  tile(r, LV_SYMBOL_EDIT, t(T::tile_tag), 4, Act::write_tag);
  tile(r, LV_SYMBOL_RIGHT, t(T::tile_slot), 4, Act::choose_slot);
  lv_obj_t* more = tileLocal(r, LV_SYMBOL_LIST, t(T::spool_details), 4, scrollToInfo);

  label(area, t(T::spool_details), &pss_font_16, kMuted);
  drawSpoolInfo(area, s);
  // "Details" scrolls to the end of the information, so all of it shows
  // under the compact header.
  lv_obj_remove_event_cb(more, scrollToInfo);
  lv_obj_add_event_cb(more, scrollToInfo, LV_EVENT_CLICKED, lv_obj_get_child(area, -1));

  drawSpoolHeader(c, s);
}

// The confirmation before a weight is saved: what the scale says, what was
// saved before, what it will be and the difference.
void drawBook(lv_obj_t* c) {
  if (!view.spool) {
    go(UiPage::none);
    return;
  }
  const SpoolView& s = *view.spool;
  lv_obj_t* top = row(c);
  lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(top, 10, 0);
  swatch(top, s.color, 22);
  lv_obj_t* name = label(top, s.brand + " " + s.material, &pss_font_20);
  lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
  lv_obj_set_width(name, 0);
  lv_obj_set_flex_grow(name, 1);
  weightDisplay(top, &pss_font_28, false);

  infoRow(c, t(T::book_before), formatGrams(s.remainingG) + " g");
  if (s.emptyG > 0) {
    const float after = std::max(0.0F, view.grossG - s.emptyG);
    infoRow(c, t(T::book_after), formatGrams(after) + " g");
    const float diff = after - s.remainingG;
    infoRow(c, t(T::book_diff), (diff > 0 ? "+" : "") + formatGrams(diff) + " g");
  } else {
    infoRow(c, t(T::book_after), t(T::book_empty_asked));
  }
  if (!view.stable) label(c, t(T::book_wait), &pss_font_16, kMuted);
  spacer(c);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 10, 0);
  lv_obj_t* cancel = pageButton(r, t(T::cancel), UiPage::none);
  actionSize(cancel);
  secondary(cancel);
  lv_obj_t* save = button(r, (std::string(LV_SYMBOL_SAVE " ") + t(T::spool_book)).c_str(), Act::book);
  actionSize(save);
  if (!view.stable) lv_obj_set_style_bg_opa(save, LV_OPA_50, 0);
}

// ---- Printer slots ----

void drawSlots(lv_obj_t* c) {
  if (view.spool && !view.spool->tool.empty()) {
    lv_obj_t* out = button(c, (std::string(LV_SYMBOL_UPLOAD " ") + t(T::pick_unassign)).c_str(), Act::take_out);
    actionSize(out);
    secondary(out);
  }
  const std::int64_t current = view.spool ? view.spool->id : 0;
  for (std::size_t p = 0; p < view.printers.size(); ++p) {
    const PrinterRow& pr = view.printers[p];
    label(c, pr.name, &pss_font_16, kMuted);
    lv_obj_t* r = row(c);
    lv_obj_set_style_pad_gap(r, 8, 0);
    for (std::size_t i = 0; i < pr.tools.size(); ++i) {
      const ToolRow& tool = pr.tools[i];
      std::string sub = tool.spoolId == 0 ? t(T::pick_slot_empty) : "#" + std::to_string(tool.spoolId);
      lv_obj_t* b = cardShape(button(r, "", Act::pick_slot, static_cast<int>(p), static_cast<int>(i)),
                              tool.color.empty() ? "#5A616BFF" : tool.color, nullptr,
                              tool.label, sub, false, tool.spoolId != 0 && tool.spoolId == current);
      lv_obj_set_width(b, (board::width - 20 - 2 * 8) / 3);
    }
  }
}

// ---- Empty spool weight ----

void drawEmptyWeight(lv_obj_t* c) {
  label(c, t(T::empty_hint), &pss_font_16, kMuted);
  for (const EmptyWeight& w : view.emptyWeights) {
    card(c, "", nullptr, w.label, formatGrams(w.grams) + " g", Act::empty_weight);
    taps.back().value = w.grams;  // the weight goes with the card's action
  }
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* g = textField(r, "", "g", true);
  lv_obj_t* ok = button(r, (std::string(LV_SYMBOL_OK " ") + t(T::ok)).c_str(), Act::empty_weight, 0, 0, 0, g);
  actionSize(ok);
}

// ---- Settings ----

void drawSettings(lv_obj_t* c) {
  pageCard(c, LV_SYMBOL_DOWN, t(T::settings_section_scale),
           status.calibrated ? t(T::sub_calibrated) : t(T::sub_not_calibrated), UiPage::scale);
  pageCard(c, LV_SYMBOL_SAVE, t(T::settings_group_saving),
           std::string(t(T::settings_auto_book)) + ": " + (status.autoBook ? t(T::sub_on) : t(T::sub_off)),
           UiPage::saving);
  pageCard(c, LV_SYMBOL_EYE_OPEN, t(T::settings_section_screen), view.texts->name(), UiPage::display);
  pageCard(c, LV_SYMBOL_WIFI, t(T::settings_group_connection),
           view.online ? t(T::sub_connected) : t(T::sub_offline), UiPage::connection);
  pageCard(c, LV_SYMBOL_SETTINGS, t(T::settings_group_system), fmt(T::about_version, status.version),
           UiPage::system);
}

void drawScalePage(lv_obj_t* c) {
  lv_obj_t* w = weightDisplay(c, &pss_font_28, false);
  lv_obj_set_flex_align(w, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  card(c, "", LV_SYMBOL_DOWN, t(T::settings_tare), t(T::calib_tare_text), Act::tare);
  pageCard(c, LV_SYMBOL_EDIT, t(T::calib_title),
           status.calibrated ? t(T::sub_calibrated) : t(T::sub_not_calibrated), UiPage::calib1);
  pageCard(c, LV_SYMBOL_PLUS, t(T::empty_spool_title), t(T::empty_spool_sub), UiPage::emptySpool);
}

// An empty spool weighed and kept under a name, for every station.
void drawEmptySpool(lv_obj_t* c) {
  label(c, t(T::empty_spool_hint), &pss_font_16, kMuted);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* name = textField(r, "", t(T::empty_spool_name), false);
  lv_textarea_set_max_length(name, 32);
  lv_obj_set_width(name, 200);
  weightDisplay(r, &pss_font_56, false);
  spacer(c);
  lv_obj_t* r2 = row(c);
  lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  actionSize(button(r2, (std::string(LV_SYMBOL_SAVE " ") + t(T::empty_spool_save)).c_str(), Act::save_empty_spool, 0, 0,
                    0, name));
}

void drawSavingPage(lv_obj_t* c) {
  lv_obj_t* b = card(c, "", LV_SYMBOL_SAVE, t(T::settings_auto_book), t(T::save_auto_hint), Act::toggle_auto_book);
  switchOn(b, status.autoBook);
  infoRow(c, t(T::save_on_place), status.autoBook ? t(T::save_on_place_auto) : t(T::save_on_place_manual));
  infoRow(c, t(T::save_on_change), status.autoBook ? t(T::save_on_change_auto) : "-");
  infoRow(c, t(T::save_on_remove), t(T::save_on_remove_home));
}

void onBrightness(lv_event_t* e) {
  lv_obj_t* s = lv_event_get_target(e);
  const int v = lv_slider_get_value(s);
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    displaySetBrightness(static_cast<std::uint8_t>(v));
  } else if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
    send(Act::set_brightness, v);
  }
}

void drawDisplayPage(lv_obj_t* c) {
  card(c, "", LV_SYMBOL_EYE_OPEN, t(T::settings_look), view.texts->name() + "  · " + view.skin.name, Act::open_look);
  card(c, "", LV_SYMBOL_LOOP, t(T::settings_rotate), "", Act::flip);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(r, 12, 0);
  lv_obj_set_style_pad_gap(r, 14, 0);
  lv_obj_set_style_bg_color(r, kBar, 0);
  lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(r, 8, 0);
  label(r, t(T::settings_brightness), &pss_font_20);
  lv_obj_t* s = lv_slider_create(r);
  lv_obj_set_height(s, 10);
  lv_obj_set_width(s, 0);
  lv_obj_set_flex_grow(s, 1);
  lv_slider_set_range(s, 20, 255);
  lv_slider_set_value(s, status.brightness, LV_ANIM_OFF);
  lv_obj_add_event_cb(s, onBrightness, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(s, onBrightness, LV_EVENT_RELEASED, nullptr);
}

void drawConnectionPage(lv_obj_t* c) {
  infoRow(c, t(T::settings_wifi), status.wifi ? t(T::sub_connected) : t(T::sub_offline));
  infoRow(c, t(T::settings_server), status.server.empty() ? "-" : status.server);
  infoRow(c, t(T::settings_pcl), view.online ? t(T::sub_connected) : t(T::sub_offline));
  if (!status.tlsSeen.empty()) {
    infoRow(c, t(T::settings_cert_short), status.tlsSeen.substr(0, std::min<std::size_t>(23, status.tlsSeen.size())) + "…");
  }
  card(c, "", LV_SYMBOL_WIFI, t(T::settings_network), t(T::settings_network_hint), Act::open_portal);
  if (status.portal) {
    label(c, fmt(T::setup_portal, status.apName), &pss_font_16, kAccentText);
    label(c, fmt(T::setup_portal_pass, status.apPass), &pss_font_16, kAccentText);
  }
}

void drawSystemPage(lv_obj_t* c) {
  lv_obj_t* v = infoRow(c, t(T::settings_version), status.version);
  lv_obj_add_flag(v, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(v, tapVersion, LV_EVENT_CLICKED, nullptr);
  infoRow(c, t(T::settings_station_id), status.stationId);
  infoRow(c, t(T::settings_scale_hw), status.scale ? t(T::hw_ready) : t(T::hw_missing));
  infoRow(c, t(T::settings_nfc), status.nfc ? t(T::hw_ready) : t(T::hw_missing));
  pageCard(c, LV_SYMBOL_POWER, t(T::settings_restart), "", UiPage::restart);
}

void drawRestart(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* q = label(c, t(T::restart_confirm), &pss_font_20);
  lv_obj_set_style_text_align(q, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 12, 0);
  lv_obj_t* no = pageButton(r, t(T::cancel), UiPage::system);
  actionSize(no);
  secondary(no);
  actionSize(button(r, (std::string(LV_SYMBOL_POWER " ") + t(T::settings_restart)).c_str(), Act::restart));
}

// ---- Firmware updates ----

// drawUpdate asks before the station installs the offered firmware.
void drawUpdate(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(c, 16, 0);
  if (!view.update) return;
  lv_obj_t* q = label(c, fmt(T::update_ask, view.update->version), &pss_font_20);
  lv_obj_set_width(q, LV_PCT(90));
  lv_label_set_long_mode(q, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(q, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 12, 0);
  lv_obj_t* later = button(r, t(T::update_later), Act::decline_update);
  actionSize(later);
  secondary(later);
  actionSize(button(r, (std::string(LV_SYMBOL_DOWNLOAD " ") + t(T::update_install)).c_str(), Act::install_update));
}

// drawUpdating shows a running update; nothing on it can be tapped.
void drawUpdating(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(c, 16, 0);
  lv_obj_t* l = label(c, fmt(T::update_running, std::to_string(view.updatePercent) + " %"), &pss_font_28);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_t* bar = lv_bar_create(c);
  lv_obj_set_size(bar, LV_PCT(80), 18);
  lv_bar_set_range(bar, 0, 100);
  lv_bar_set_value(bar, view.updatePercent, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(bar, kAccent, LV_PART_INDICATOR);
  lv_obj_set_style_text_align(label(c, t(T::update_keep_power), &pss_font_20, kMuted), LV_TEXT_ALIGN_CENTER, 0);
}

// ---- Calibration, in two steps ----

void stepLine(lv_obj_t* c, int n) {
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 6, 0);
  for (int i = 1; i <= 2; ++i) {
    lv_obj_t* dot = lv_obj_create(r);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, i == n ? 22 : 10, 10);
    lv_obj_set_style_radius(dot, 5, 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(dot, i <= n ? kAccent : kBar, 0);
  }
  label(r, fmt(T::calib_step, std::to_string(n)), &pss_font_16, kMuted);
}

void drawCalib1(lv_obj_t* c) {
  stepLine(c, 1);
  label(c, t(T::calib_tare_text), &pss_font_20);
  weightDisplay(c, &pss_font_56, true);
  spacer(c);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_gap(r, 10, 0);
  lv_obj_t* tare = button(r, (std::string(LV_SYMBOL_DOWN " ") + t(T::settings_tare)).c_str(), Act::tare);
  actionSize(tare);
  secondary(tare);
  actionSize(pageButton(r, (std::string(t(T::next)) + " " LV_SYMBOL_RIGHT).c_str(), UiPage::calib2));
}

void drawCalib2(lv_obj_t* c) {
  stepLine(c, 2);
  label(c, t(T::calib_weight_text), &pss_font_20);
  lv_obj_t* r = row(c);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_t* g = textField(r, "", "g", true);
  lv_obj_set_width(g, 150);
  weightDisplay(r, &pss_font_56, false);
  spacer(c);
  lv_obj_t* r2 = row(c);
  lv_obj_set_flex_align(r2, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  actionSize(button(r2, (std::string(LV_SYMBOL_OK " ") + t(T::settings_calibrate)).c_str(), Act::calibrate, 0, 0, 0, g));
}

void drawCalibDone(lv_obj_t* c) {
  lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  label(c, LV_SYMBOL_OK, &pss_font_28, kSuccess);
  label(c, t(T::calib_done), &pss_font_20);
  weightDisplay(c, &pss_font_56, true);
  actionSize(pageButton(c, t(T::done), UiPage::scale));
}

void drawAbout(lv_obj_t* c) {
  label(c, "PCL Spool Station", &pss_font_28);
  label(c, fmt(T::about_version, status.version), &pss_font_20, kMuted);
  label(c, t(T::about_76cb), &pss_font_20);
  label(c, t(T::about_prusa), &pss_font_20);
  label(c, t(T::about_independent), &pss_font_16, kMuted);
}

const char* pageTitle(UiPage p) {
  switch (p) {
    case UiPage::scale: return t(T::settings_section_scale);
    case UiPage::saving: return t(T::settings_group_saving);
    case UiPage::display: return t(T::settings_section_screen);
    case UiPage::connection: return t(T::settings_group_connection);
    case UiPage::system: return t(T::settings_group_system);
    case UiPage::calib1:
    case UiPage::calib2:
    case UiPage::calibDone: return t(T::calib_title);
    case UiPage::emptySpool: return t(T::empty_spool_title);
    case UiPage::about: return t(T::settings_about);
    case UiPage::book: return t(T::spool_book);
    case UiPage::restart: return t(T::settings_restart);
    case UiPage::update: return t(T::update_title);
    default: return nullptr;
  }
}

bool drawPage(lv_obj_t* c) {
  switch (page) {
    case UiPage::scale: drawScalePage(c); return true;
    case UiPage::saving: drawSavingPage(c); return true;
    case UiPage::display: drawDisplayPage(c); return true;
    case UiPage::connection: drawConnectionPage(c); return true;
    case UiPage::system: drawSystemPage(c); return true;
    case UiPage::calib1: drawCalib1(c); return true;
    case UiPage::calib2: drawCalib2(c); return true;
    case UiPage::calibDone: drawCalibDone(c); return true;
    case UiPage::emptySpool: drawEmptySpool(c); return true;
    case UiPage::about: drawAbout(c); return true;
    case UiPage::book: drawBook(c); return true;
    case UiPage::restart: drawRestart(c); return true;
    case UiPage::update: drawUpdate(c); return true;
    default: return false;
  }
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
  std::string s = std::to_string(static_cast<int>(view.screen)) + "|" + std::to_string(static_cast<int>(page)) + "|" +
                  view.texts->code() + std::to_string(reinterpret_cast<std::uintptr_t>(view.texts.get())) +
                  view.skin.id + std::to_string(view.skin.accent) + std::to_string(view.languages.size()) +
                  std::to_string(view.skins.size()) + std::to_string(view.lookOffline) + "|" +
                  std::to_string(view.online) + std::to_string(status.wifi) + std::to_string(status.portal) +
                  std::to_string(status.scale) + std::to_string(status.nfc) + std::to_string(status.calibrated) +
                  std::to_string(status.autoBook) + "|" + view.stationName + "|" + view.tagUid + view.tagFormat +
                  view.tagMatch + std::to_string(view.tagRead) + "|" + std::to_string(view.busy) +
                  std::to_string(static_cast<int>(view.message.key)) + view.message.detail + "|" +
                  std::to_string(view.writeBlock) + "|" + view.query + std::to_string(view.inStock) +
                  std::to_string(view.materials.size()) + std::to_string(view.spools.size()) +
                  std::to_string(view.printers.size()) + "|" + std::to_string(static_cast<int>(view.pairing)) +
                  status.pairCode + status.tlsSeen + "|" + (view.update ? view.update->version : std::string()) +
                  std::to_string(view.updatePercent);
  // The confirmation shows what the weight would make of the spool, and the
  // start screen's hint follows the steadiness.
  if (page == UiPage::book || view.screen == Screen::home) s += "|" + std::to_string(view.stable);
  if (view.spool) {
    s += "|" + std::to_string(view.spool->id) + formatGrams(view.spool->remainingG) + view.spool->tool +
         std::to_string(view.spool->tagged) + formatGrams(view.bookedG);
  }
  return s;
}

std::string lastPlace;  // screen and page last drawn, for the fade on a change

void redraw() {
  applySkin(view.skin);
  taps.clear();
  head = nullptr;
  headMore = nullptr;
  lv_obj_clean(root);
  weightLabel = nullptr;
  steadyLabel = nullptr;

  // The setup screen stands in for home and pairing while there is no server yet.
  const bool setup = !status.wifi && status.portal && status.server.empty() &&
                     (view.screen == Screen::home || view.screen == Screen::pairing);
  // The screen's own pages belong to the settings, except the confirmation
  // before saving, which belongs to the spool.
  const bool bookPage = page == UiPage::book;
  const bool updatePage = page == UiPage::update;
  if ((bookPage && view.screen != Screen::spool) || (updatePage && (view.screen != Screen::home || !view.update)) ||
      (!bookPage && !updatePage && page != UiPage::none && view.screen != Screen::settings)) {
    page = UiPage::none;
  }
  // A calibration that worked finishes its steps.
  if (page == UiPage::calib2 && view.message.key == T::settings_calibrated) page = UiPage::calibDone;
  // A weight that was saved ends the confirmation.
  if (page == UiPage::book && view.message.key == T::spool_booked) page = UiPage::none;
  // So does an empty spool that was saved.
  if (page == UiPage::emptySpool && view.message.key == T::empty_saved) page = UiPage::scale;

  const char* title = page != UiPage::none ? pageTitle(page) : titleOf(view.screen);
  if (view.updatePercent >= 0) title = t(T::update_title);
  topBar(setup ? t(T::setup_title)
               : title != nullptr ? title
                                  : (view.stationName.empty() ? t(T::home_title) : view.stationName.c_str()),
         // Home and pairing are start screens: they offer the settings, not "back".
         view.updatePercent < 0 &&
             (page != UiPage::none || (view.screen != Screen::home && view.screen != Screen::pairing && !setup)));

  lv_obj_t* c = nullptr;
  body(c);
  content = c;

  if (view.updatePercent >= 0) {
    drawUpdating(c);
  } else if (setup) {
    drawSetup(c);
  } else if (!drawPage(c)) {
    switch (view.screen) {
      case Screen::home: drawHome(c); break;
      case Screen::spool: drawSpool(c); break;
      case Screen::materials: drawMaterials(c); break;
      case Screen::spools: drawSpools(c); break;
      case Screen::slots: drawSlots(c); break;
      case Screen::empty_weight: drawEmptyWeight(c); break;
      case Screen::writing: drawWriting(c); break;
      case Screen::settings: drawSettings(c); break;
      case Screen::look: drawLook(c); break;
      case Screen::setup: drawSetup(c); break;
      case Screen::pairing: drawPairing(c); break;
    }
  }
  toast();
  // Room under the content for the toast, so it covers no action.
  if (view.message.key != T::count_) {
    lv_obj_t* scrolling = view.screen == Screen::spool && page == UiPage::none && view.spool ? lv_obj_get_child(c, 0) : c;
    if (scrolling != nullptr) lv_obj_set_style_pad_bottom(scrolling, 70, 0);
  }

  // A short fade when the place changes, none when only data changes.
  const std::string place = std::to_string(static_cast<int>(view.screen)) + "/" + std::to_string(static_cast<int>(page));
  if (place != lastPlace) {
    lastPlace = place;
    lv_obj_fade_in(c, 120, 0);
  }

  keyboard = lv_keyboard_create(root);
  // The keyboard lies over the lower half instead of joining the column.
  lv_obj_add_flag(keyboard, LV_OBJ_FLAG_FLOATING);
  lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_event_cb(keyboard, hideKeyboard, LV_EVENT_ALL, nullptr);
}

// A message that is no error goes by itself after kToastMs.
constexpr std::uint32_t kToastMs = 3000;
std::string toastSeen;
std::uint32_t toastSince = 0;

void toastTimer(std::uint32_t now) {
  if (view.message.key == T::count_ || view.message.error) {
    toastSeen.clear();
    return;
  }
  const std::string key = std::to_string(static_cast<int>(view.message.key)) + view.message.detail;
  if (key != toastSeen) {
    toastSeen = key;
    toastSince = now;
  } else if (now - toastSince >= kToastMs) {
    toastSeen.clear();
    send(Act::dismiss);
  }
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
    saverShow();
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
  saverTick(now);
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
  // A page of the screen's own clears drawnSignature from its callback; the
  // redraw happens here, outside the callback.
  if (fresh || drawnSignature.empty()) {
    const std::string sig = signature();
    if (sig != drawnSignature) {
      drawnSignature = sig;
      redraw();
    } else if (weightLabel != nullptr) {
      lv_label_set_text(weightLabel, (formatGrams(view.grossG) + " g").c_str());
      if (steadyLabel != nullptr) {
        lv_label_set_text(steadyLabel, steadyText());
        styleSteady(steadyLabel);
      }
    }
  }
  if (bootRunning() && bootTick(status.wifi, status.portal, view.online, millis())) {
    lv_scr_load(root);
    bootEnd();
    if (aboutAfterBoot) {
      aboutAfterBoot = false;
      go(UiPage::about);
    }
  }
  if (!bootRunning()) {
    saver(millis());
    toastTimer(millis());
  }
  lv_timer_handler();
}

}  // namespace pss
