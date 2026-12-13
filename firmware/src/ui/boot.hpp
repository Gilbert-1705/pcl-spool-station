// The boot screen: the station's picture (a spool on a scale) with its name.
// The scale's display counts from 0 to 100 g as the start goes on, and the
// spool fills with it; each step of the start moves the count on.
#pragma once

#include <lvgl.h>

#include <cstdint>

namespace pss {

// bootBegin shows the boot screen. Call it once the display is up.
void bootBegin();

// bootProgress lets the count run up to percent (0 ... 100) and draws while it
// does, for the steps of the start that block (scale, NFC, files).
void bootProgress(int percent);

// bootRunning reports whether the boot screen is on show.
bool bootRunning();

// bootTick moves the count on from the loop: Wi-Fi up or the setup portal
// open is 90, the server answering or the time running out is 100. It
// returns true once the count has reached 100 and stood there a moment;
// the caller then shows its own screen.
bool bootTick(bool wifi, bool portal, bool online, std::uint32_t nowMs);

// bootEnd removes the boot screen.
void bootEnd();

// The screen saver shows the same picture with the weight on the scale's
// display and moves it by a pixel or two now and then.
void saverShow(float grams);
void saverTick(float grams, std::uint32_t nowMs);
bool saverOn();
// saverHide goes back to the screen back.
void saverHide(lv_obj_t* back);

}  // namespace pss
