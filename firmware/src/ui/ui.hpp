// The screens, drawn with LVGL from the View the worker publishes.
#pragma once

namespace pss {

void uiBegin();

// uiLoop redraws what changed and runs LVGL. Call it from loop().
void uiLoop();

}  // namespace pss
