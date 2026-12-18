// The worker: owns the scale, the NFC reader, the network and the Flow, on
// its own task. The screen sends it Actions and draws the View it publishes.
#pragma once

#include <cstdint>
#include <string>

#include "core/flow.hpp"

namespace pss {

enum class Act : std::uint8_t {
  home,
  back,
  settings,
  choose_spool,
  create_spool,
  search,
  toggle_stock,
  more_materials,
  pick_material,
  more_spools,
  pick_spool,
  add_spool,
  book,
  empty_weight,
  write_tag,
  choose_slot,
  pick_slot,
  take_out,
  dismiss,
  open_look,
  pick_lang,
  pick_skin,
  // settings, handled by the app
  tare,
  calibrate,
  save_empty_spool,  // text: the name; the weight is the scale's
  flip,
  toggle_auto_book,
  set_brightness,  // a: 20 ... 255
  open_portal,
  restart,
  reset_pairing,
  // firmware updates
  install_update,  // the offer the view shows
  decline_update,  // hides it until another version is offered
};

struct Action {
  Act act;
  int a = 0;
  int b = 0;
  float value = 0;
  char text[48] = {};
};

// What the screen needs besides the Flow's view.
struct Status {
  bool wifi = false;
  bool scale = false;
  bool nfc = false;
  bool portal = false;
  bool flipped = false;
  bool autoBook = false;
  bool calibrated = false;  // the scale has a factor of its own, not the default
  std::uint8_t brightness = 200;  // of the backlight, as set
  std::string stationId;
  std::string server;
  std::string apName;
  std::string apPass;  // WPA2 password of the setup network, new at every start
  std::string version;
  std::string tlsSeen;  // fingerprint of the https server's certificate, AB:CD:...
  std::string pairCode;  // shown while the station waits to be paired
};

void appStart();

// send queues an action for the worker. It never blocks the screen.
void send(const Action& a);
inline void send(Act act, int a = 0, int b = 0, float value = 0) {
  Action x{act, a, b, value, {}};
  send(x);
}

// snapshot copies the latest View and Status; it returns false when nothing
// changed since the revision given.
bool snapshot(std::uint32_t since, View& view, Status& status);

}  // namespace pss
