// The screen and touch, handed to LVGL.
#pragma once

#include <cstdint>

namespace pss {

// displayBegin brings up the panel, the backlight and LVGL's display and
// input drivers. flipped turns the picture by 180 degrees.
bool displayBegin(bool flipped, std::uint8_t brightness);

void displaySetFlipped(bool flipped);
void displaySetBrightness(std::uint8_t brightness);

}  // namespace pss
