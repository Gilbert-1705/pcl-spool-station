// The little of Arduino that the screens and LVGL's tick need on a PC.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// millis is the simulator's clock; main.cpp advances it.
uint32_t millis(void);
// delay advances that clock.
void delay(uint32_t ms);

#ifdef __cplusplus
}
#endif
