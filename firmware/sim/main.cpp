// Screen simulator: runs the station's UI code (src/ui/ui.cpp) with the
// firmware's LVGL settings and fonts against a frame buffer, sets the View
// and Status of a number of scenes and writes each screen as a PNG file.
// All data shown is made up; addresses are from the documentation range
// 192.0.2.0/24.
//
//   sim <dir>    write <dir>/<lang>-<scene>.png for en and de

#include <lvgl.h>
#include <zlib.h>

#include <cstdint>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "app/app.hpp"
#include "hal/board.hpp"
#include "ui/boot.hpp"
#include "ui/ui.hpp"

namespace {
std::uint32_t clockMs = 0;
}

extern "C" std::uint32_t millis(void) { return clockMs; }
extern "C" void delay(std::uint32_t ms) { clockMs += ms; }

namespace pss {
namespace {
View simView;
Status simStatus;
std::uint32_t revision = 1;
}  // namespace

// What app.cpp provides on the station: here the UI only draws.
void send(const Action&) {}
bool snapshot(std::uint32_t since, View& view, Status& status) {
  if (since == revision) return false;
  view = simView;
  view.revision = revision;
  status = simStatus;
  return true;
}
void displaySetFlipped(bool) {}
void displaySetBrightness(std::uint8_t) {}
}  // namespace pss

namespace {

using namespace pss;

constexpr int W = board::width;
constexpr int H = board::height;
std::vector<std::uint8_t> rgb(static_cast<std::size_t>(W) * H * 3);

void flush(lv_disp_drv_t* drv, const lv_area_t* a, lv_color_t* px) {
  for (int y = a->y1; y <= a->y2; ++y) {
    for (int x = a->x1; x <= a->x2; ++x, ++px) {
      lv_color32_t c;
      c.full = lv_color_to32(*px);
      std::uint8_t* o = &rgb[(static_cast<std::size_t>(y) * W + x) * 3];
      o[0] = c.ch.red;
      o[1] = c.ch.green;
      o[2] = c.ch.blue;
    }
  }
  lv_disp_flush_ready(drv);
}

void put32(std::vector<std::uint8_t>& v, std::uint32_t x) {
  for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<std::uint8_t>(x >> s));
}

void chunk(std::FILE* f, const char* type, const std::vector<std::uint8_t>& data) {
  std::vector<std::uint8_t> head;
  put32(head, static_cast<std::uint32_t>(data.size()));
  head.insert(head.end(), type, type + 4);
  uLong crc = crc32(0, reinterpret_cast<const Bytef*>(type), 4);
  crc = crc32(crc, data.data(), static_cast<uInt>(data.size()));
  std::vector<std::uint8_t> tail;
  put32(tail, static_cast<std::uint32_t>(crc));
  std::fwrite(head.data(), 1, head.size(), f);
  std::fwrite(data.data(), 1, data.size(), f);
  std::fwrite(tail.data(), 1, tail.size(), f);
}

bool writePng(const std::string& path) {
  std::vector<std::uint8_t> raw;
  raw.reserve(static_cast<std::size_t>(H) * (W * 3 + 1));
  for (int y = 0; y < H; ++y) {
    raw.push_back(0);  // filter: none
    raw.insert(raw.end(), rgb.begin() + static_cast<long>(y) * W * 3, rgb.begin() + static_cast<long>(y + 1) * W * 3);
  }
  uLongf size = compressBound(static_cast<uLong>(raw.size()));
  std::vector<std::uint8_t> z(size);
  if (compress2(z.data(), &size, raw.data(), static_cast<uLong>(raw.size()), 6) != Z_OK) return false;
  z.resize(size);

  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  static const std::uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::fwrite(sig, 1, sizeof sig, f);
  std::vector<std::uint8_t> ihdr;
  put32(ihdr, W);
  put32(ihdr, H);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});  // 8 bit, RGB
  chunk(f, "IHDR", ihdr);
  chunk(f, "IDAT", z);
  chunk(f, "IEND", {});
  return std::fclose(f) == 0;
}

// An animation as APNG: the first frame whole, every further one only the
// rectangle that changed. Browsers and GitHub show it moving; other viewers
// show the first frame.
struct Frame {
  std::vector<std::uint8_t> rgb;
  int delayMs;
};

void put16(std::vector<std::uint8_t>& v, std::uint16_t x) {
  v.push_back(static_cast<std::uint8_t>(x >> 8));
  v.push_back(static_cast<std::uint8_t>(x));
}

bool deflateRows(const std::vector<std::uint8_t>& img, int x0, int y0, int w, int h, std::vector<std::uint8_t>& z) {
  std::vector<std::uint8_t> raw;
  raw.reserve(static_cast<std::size_t>(h) * (w * 3 + 1));
  for (int y = y0; y < y0 + h; ++y) {
    raw.push_back(0);
    const auto row = img.begin() + (static_cast<long>(y) * W + x0) * 3;
    raw.insert(raw.end(), row, row + static_cast<long>(w) * 3);
  }
  uLongf size = compressBound(static_cast<uLong>(raw.size()));
  z.resize(size);
  if (compress2(z.data(), &size, raw.data(), static_cast<uLong>(raw.size()), 9) != Z_OK) return false;
  z.resize(size);
  return true;
}

bool writeApng(const std::string& path, const std::vector<Frame>& frames) {
  // Frames that change nothing lengthen the one before.
  std::vector<Frame> list;
  for (const Frame& f : frames) {
    if (!list.empty() && list.back().rgb == f.rgb) {
      list.back().delayMs += f.delayMs;
    } else {
      list.push_back(f);
    }
  }
  std::FILE* out = std::fopen(path.c_str(), "wb");
  if (out == nullptr) return false;
  static const std::uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  std::fwrite(sig, 1, sizeof sig, out);
  std::vector<std::uint8_t> ihdr;
  put32(ihdr, W);
  put32(ihdr, H);
  ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
  chunk(out, "IHDR", ihdr);
  std::vector<std::uint8_t> actl;
  put32(actl, static_cast<std::uint32_t>(list.size()));
  put32(actl, 0);  // play for ever
  chunk(out, "acTL", actl);

  std::uint32_t seq = 0;
  for (std::size_t i = 0; i < list.size(); ++i) {
    int x0 = 0, y0 = 0, x1 = W - 1, y1 = H - 1;
    if (i > 0) {
      x0 = W; y0 = H; x1 = -1; y1 = -1;
      const auto& a = list[i - 1].rgb;
      const auto& b = list[i].rgb;
      for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
          const std::size_t k = (static_cast<std::size_t>(y) * W + x) * 3;
          if (a[k] != b[k] || a[k + 1] != b[k + 1] || a[k + 2] != b[k + 2]) {
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
          }
        }
      }
    }
    const int w = x1 - x0 + 1;
    const int h = y1 - y0 + 1;
    std::vector<std::uint8_t> fctl;
    put32(fctl, seq++);
    put32(fctl, static_cast<std::uint32_t>(w));
    put32(fctl, static_cast<std::uint32_t>(h));
    put32(fctl, static_cast<std::uint32_t>(x0));
    put32(fctl, static_cast<std::uint32_t>(y0));
    put16(fctl, static_cast<std::uint16_t>(list[i].delayMs));
    put16(fctl, 1000);
    fctl.push_back(0);  // dispose: none
    fctl.push_back(0);  // blend: source
    chunk(out, "fcTL", fctl);
    std::vector<std::uint8_t> z;
    if (!deflateRows(list[i].rgb, x0, y0, w, h, z)) {
      std::fclose(out);
      return false;
    }
    if (i == 0) {
      chunk(out, "IDAT", z);
    } else {
      std::vector<std::uint8_t> fdat;
      put32(fdat, seq++);
      fdat.insert(fdat.end(), z.begin(), z.end());
      chunk(out, "fdAT", fdat);
    }
  }
  chunk(out, "IEND", {});
  return std::fclose(out) == 0;
}

// settle lets the UI pick up the new View and LVGL draw it.
void settle() {
  for (int i = 0; i < 30; ++i) {
    clockMs += 33;
    uiLoop();
  }
}

lv_obj_t* findTextarea(lv_obj_t* o) {
  if (lv_obj_check_type(o, &lv_textarea_class)) return o;
  for (std::uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) {
    if (lv_obj_t* t = findTextarea(lv_obj_get_child(o, i))) return t;
  }
  return nullptr;
}

SpoolView spool(std::int64_t id, float left) {
  SpoolView s;
  s.id = id;
  s.material = "PETG Black";
  s.brand = "Example";
  s.type = "PETG";
  s.color = "#1A1A1AFF";
  s.remainingG = left;
  s.fullG = 1000;
  s.emptyG = 250;
  s.location = "Shelf";
  return s;
}

struct Scene {
  const char* name;
  std::function<void(View&, Status&)> set;
  bool keyboard = false;
  const char* tap = nullptr;    // tap the button whose text ends so ("a|b": either), after drawing
  const char* untap = nullptr;  // and this one after the picture, to leave the screen as it was
  std::function<void()> act;    // anything else to do before the picture
};

lv_obj_t* findClickableLabel(lv_obj_t* o) {
  if (lv_obj_check_type(o, &lv_label_class) && std::string(lv_label_get_text(o)) == "Version") {
    lv_obj_t* up = lv_obj_get_parent(o);
    if (lv_obj_has_flag(up, LV_OBJ_FLAG_CLICKABLE)) return up;
  }
  for (std::uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) {
    if (lv_obj_t* l = findClickableLabel(lv_obj_get_child(o, i))) return l;
  }
  return nullptr;
}

void dumpTree(lv_obj_t* o, int d) {
  lv_area_t a;
  lv_obj_get_coords(o, &a);
  std::printf("%*s%s %d,%d %dx%d %s\n", d * 2, "", lv_obj_check_type(o, &lv_label_class) ? "label" : "obj", a.x1, a.y1,
              a.x2 - a.x1 + 1, a.y2 - a.y1 + 1,
              lv_obj_check_type(o, &lv_label_class) ? lv_label_get_text(o) : "");
  for (std::uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) dumpTree(lv_obj_get_child(o, i), d + 1);
}

// scrollSpool scrolls the spool's information, as a finger would.
lv_obj_t* findScrollable(lv_obj_t* o) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_scroll_bottom(o) > 0) return o;
  for (std::uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) {
    if (lv_obj_t* f = findScrollable(lv_obj_get_child(o, i))) return f;
  }
  return nullptr;
}

void scrollSpool(int y) {
  if (lv_obj_t* area = findScrollable(lv_scr_act())) lv_obj_scroll_to_y(area, y, LV_ANIM_OFF);
}

// sevenTaps taps the station's line in the settings seven times and lets the
// boot animation run out, as a person finding the thank-you would.
void sevenTaps() {
  lv_obj_t* line = findClickableLabel(lv_scr_act());
  if (line == nullptr) return;
  for (int i = 0; i < 7; ++i) {
    clockMs += 200;
    lv_event_send(line, LV_EVENT_CLICKED, nullptr);
  }
  for (int i = 0; i < 600 && bootRunning(); ++i) {
    clockMs += 10;
    uiLoop();
  }
}

lv_obj_t* findButton(lv_obj_t* o, const char* tail);

void tapOne(const char* tails);
void settle();

// tapButton taps one button, or several in turn ("a>b").
void tapButton(const char* seq) {
  std::string all = seq;
  std::size_t start = 0;
  while (true) {
    const std::size_t gt = all.find('>', start);
    tapOne(all.substr(start, gt == std::string::npos ? std::string::npos : gt - start).c_str());
    settle();
    if (gt == std::string::npos) break;
    start = gt + 1;
  }
}

void tapOne(const char* tails) {
  std::string all = tails;
  std::size_t start = 0;
  while (start <= all.size()) {
    const std::size_t bar = all.find('|', start);
    const std::string one = all.substr(start, bar == std::string::npos ? std::string::npos : bar - start);
    if (lv_obj_t* b = findButton(lv_scr_act(), one.c_str())) {
      lv_event_send(b, LV_EVENT_CLICKED, nullptr);
      return;
    }
    if (bar == std::string::npos) break;
    start = bar + 1;
  }
}

// findButton finds the button whose label text ends with the given text.
lv_obj_t* findButton(lv_obj_t* o, const char* tail) {
  if (lv_obj_check_type(o, &lv_label_class)) {
    const std::string text = lv_label_get_text(o);
    const std::string end = tail;
    if (text.find(end) != std::string::npos) {
      // The label may sit in a column inside the button (cards).
      for (lv_obj_t* up = lv_obj_get_parent(o); up != nullptr; up = lv_obj_get_parent(up)) {
        if (lv_obj_check_type(up, &lv_btn_class)) return up;
      }
    }
  }
  for (std::uint32_t i = 0; i < lv_obj_get_child_cnt(o); ++i) {
    if (lv_obj_t* b = findButton(lv_obj_get_child(o, i), tail)) return b;
  }
  return nullptr;
}

void base(View& v, Status& s) {
  v = View{};
  s = Status{};
  s.wifi = true;
  s.scale = true;
  s.nfc = true;
  s.server = "https://pcl.example.test";
  s.stationId = "st_000000000000";
  s.version = "0.2.0-sim";
  s.apName = "PCL-Spool-0000";
  s.apPass = "demo-pass";
  v.online = true;
  v.stationName = "Spool station";
  v.emptyWeights = {{"Prusament (cardboard)", 193}, {"Plastic 1 kg", 250}, {"Cardboard 1 kg", 140}};
}

const std::vector<Scene>& scenes() {
  auto spoolScene = [](View& v, Status&) {
    v.screen = Screen::spool;
    v.spool = spool(67, 640);
    v.grossG = 890;
    v.stable = true;
  };
  static const std::vector<Scene> list = {
      {"setup",
       [](View& v, Status& s) {
         s.wifi = false;
         s.portal = true;
         s.server.clear();
         v.online = false;
       }},
      {"pairing",
       [](View& v, Status& s) {
         v.screen = Screen::pairing;
         v.pairing = PairState::required;
         s.pairCode = "123456";
       }},
      {"home", [](View&, Status&) {}},
      {"home-measuring", [](View& v, Status&) { v.grossG = 412; v.stable = false; }},
      {"home-no-scale", [](View&, Status& s) { s.scale = false; }},
      {"home-offline",
       [](View& v, Status&) {
         v.online = false;
         v.message = Message{T::err_network, "no connection to 192.0.2.10:443", true};
       }},
      {"spool-slot-refused",
       [spoolScene](View& v, Status& s) {
         spoolScene(v, s);
         v.message = Message{T::err_tool_loaded, "PLA", true};
       }},
      {"home-saved", [](View& v, Status&) { v.message = Message{T::spool_booked, "640", false}; }},
      {"home-update", [](View& v, Status&) {
         FirmwareOffer o;
         o.version = "0.2.2";
         o.size = 1534976;
         v.update = o;
       }},
      {"home-update-ask", [](View& v, Status&) {
         FirmwareOffer o;
         o.version = "0.2.2";
         o.size = 1534976;
         v.update = o;
       }, false, "Update 0.2.2"},
      {"home-updating", [](View& v, Status&) { v.updatePercent = 42; }},
      {"home-update-failed", [](View& v, Status&) { v.message = Message{T::update_failed, "signature", true}; }},
      {"materials",
       [](View& v, Status&) {
         v.screen = Screen::materials;
         v.materials = {{"m1", "PETG Black", "Example", "PETG", "#1A1A1AFF", 4},
                        {"m2", "PLA Signal Orange", "Example", "PLA", "#FF7A1AFF", 2},
                        {"m3", "PLA Galaxy Silver", "Sample", "PLA", "#B8BCC2FF", 1},
                        {"m4", "ASA White", "Sample", "ASA", "#F4F5F7FF", 0}};
       }},
      {"spools",
       [](View& v, Status&) {
         v.screen = Screen::spools;
         v.material = MaterialRow{"m1", "PETG Black", "Example", "PETG", "#1A1A1AFF", 4};
         for (int i = 0; i < 4; ++i) v.spools.push_back(spool(67 + i, 1000 - 120.0F * i));
         v.spools[1].tagged = true;
         v.spools[2].toolPrinter = "Printer A";
         v.spools[2].tool = "0.1";
         v.spool = v.spools[0];
       }},
      {"spool", spoolScene},
      {"spool-tag",
       [spoolScene](View& v, Status& s) {
         spoolScene(v, s);
         v.tagPresent = true;
         v.tagRead = true;
         v.tagUid = "E0040108AAAAAAAA";
       }},
      {"spool-scrolled", spoolScene, false, nullptr, nullptr, [] { scrollSpool(110); }},
      {"spool-end", spoolScene, false, nullptr, nullptr, [] { scrollSpool(400); }},
      {"spool-book", spoolScene, false, "Save|Speichern"},
      {"slots",
       [](View& v, Status&) {
         v.screen = Screen::slots;
         v.spool = spool(67, 640);
         v.spool->toolPrinter = "Printer A";
         v.spool->tool = "0.1";
         PrinterRow a;
         a.id = "a";
         a.name = "Printer A";
         for (int i = 0; i < 5; ++i) {
           ToolRow t;
           t.id = "0." + std::to_string(i);
           t.label = "Slot 0." + std::to_string(i);
           if (i == 1) { t.spoolId = 67; t.color = "#1A1A1AFF"; }
           if (i == 2) { t.spoolId = 12; t.color = "#FF7A1AFF"; }
           a.tools.push_back(t);
         }
         v.printers = {a};
       }},
      {"empty-weight", [](View& v, Status&) { v.screen = Screen::empty_weight; }},
      {"settings", [](View& v, Status&) { v.screen = Screen::settings; }},
      {"settings-scale", [](View& v, Status&) { v.screen = Screen::settings; }, false, "Scale|Waage"},
      {"settings-empty-spool", [](View& v, Status&) { v.screen = Screen::settings; v.grossG = 224; v.stable = true; }, false,
       "Scale|Waage>Weigh an empty spool|Leere Spule wiegen"},
      {"settings-saving", [](View& v, Status& s) { v.screen = Screen::settings; s.autoBook = true; }, false, "Saving|Speicherung"},
      {"settings-display", [](View& v, Status&) { v.screen = Screen::settings; }, false, "Screen|Anzeige"},
      {"settings-connection", [](View& v, Status& s) { v.screen = Screen::settings; s.tlsSeen = "AB:CD:EF:01:23:45:67:89:AB:CD:EF:01"; }, false, "Connection|Verbindung"},
      {"settings-system", [](View& v, Status&) { v.screen = Screen::settings; }, false, "System"},
      {"settings-restart", [](View& v, Status&) { v.screen = Screen::settings; }, false, "System>Restart|Neu starten"},
      {"calibrate-1", [](View& v, Status&) { v.screen = Screen::settings; }, false, "Scale|Waage>Calibrate scale|Waage kalibrieren"},
      {"calibrate-2", [](View& v, Status&) { v.screen = Screen::settings; }, false, "Scale|Waage>Calibrate scale|Waage kalibrieren>Next|Weiter"},
      {"calibrate-keyboard", [](View& v, Status&) { v.screen = Screen::settings; }, true, "Scale|Waage>Calibrate scale|Waage kalibrieren>Next|Weiter"},
      {"calibrate-done", [](View& v, Status&) { v.screen = Screen::settings; v.grossG = 500; v.stable = true; }, false,
       "Scale|Waage>Calibrate scale|Waage kalibrieren>Next|Weiter", nullptr,
       [] {
         simView.message = Message{T::settings_calibrated, "500", false};
         ++revision;
       }},
      {"look", [](View& v, Status&) { v.screen = Screen::look; }},
      {"about", [](View& v, Status&) { v.screen = Screen::settings; }, false, "System", nullptr, sevenTaps},
  };
  return list;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : ".";

  lv_init();
  static lv_disp_draw_buf_t buf;
  static std::vector<lv_color_t> pixels(static_cast<std::size_t>(W) * H);
  lv_disp_draw_buf_init(&buf, pixels.data(), nullptr, W * H);
  static lv_disp_drv_t drv;
  lv_disp_drv_init(&drv);
  drv.hor_res = W;
  drv.ver_res = H;
  drv.flush_cb = flush;
  drv.draw_buf = &buf;
  lv_disp_drv_register(&drv);

  int failed = 0;
  // The boot screen as an animation: the count runs to 100 g, holds, and
  // starts again. Then a still part way, then on to the scenes.
  bootBegin();
  {
    std::vector<Frame> frames;
    frames.push_back({rgb, 700});
    for (int g = 2; g <= 100; g += 2) {
      bootProgress(g);
      frames.push_back({rgb, g == 100 ? 1800 : 30});
    }
    if (!writeApng(dir + "/boot-animated.png", frames)) ++failed;
  }
  bootEnd();
  bootBegin();
  bootProgress(50);
  lv_obj_invalidate(lv_scr_act());
  lv_timer_handler();
  if (!writePng(dir + "/boot-50.png")) ++failed;
  uiBegin();
  base(simView, simStatus);
  ++revision;
  for (int i = 0; i < 400 && bootRunning(); ++i) {
    clockMs += 10;
    uiLoop();
    if (i == 60) {
      lv_obj_invalidate(lv_scr_act());
      lv_timer_handler();
      if (!writePng(dir + "/boot-100.png")) ++failed;
    }
  }
  if (bootRunning()) {
    std::fprintf(stderr, "the boot screen did not end\n");
    ++failed;
  }
  for (const char* lang : {"en", "de"}) {
    for (const Scene& scene : scenes()) {
      // Home first, so a page of the screen's own from the scene before ends.
      base(simView, simStatus);
      simView.texts = Catalog::builtin(lang);
      ++revision;
      settle();
      base(simView, simStatus);
      simView.texts = Catalog::builtin(lang);
      scene.set(simView, simStatus);
      ++revision;
      settle();
      if (scene.tap != nullptr) {
        tapButton(scene.tap);
        settle();
      }
      if (scene.act) {
        scene.act();
        settle();
      }
      if (scene.keyboard) {
        if (lv_obj_t* ta = findTextarea(lv_scr_act())) lv_event_send(ta, LV_EVENT_FOCUSED, nullptr);
        settle();
      }
      lv_obj_invalidate(lv_scr_act());
      settle();
      if (std::getenv("SIM_TREE") != nullptr && std::string(scene.name) == std::getenv("SIM_TREE")) dumpTree(lv_scr_act(), 0);
      const std::string path = dir + "/" + lang + "-" + scene.name + ".png";
      if (writePng(path)) {
        std::printf("%s\n", path.c_str());
        if (scene.untap != nullptr) {
          tapButton(scene.untap);
          settle();
        }
      } else {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        ++failed;
      }
    }
  }
  // The screen saver, over the last scene.
  saverShow();
  settle();
  lv_obj_invalidate(lv_scr_act());
  settle();
  if (!writePng(dir + "/saver.png")) ++failed;
  return failed == 0 ? 0 : 1;
}
