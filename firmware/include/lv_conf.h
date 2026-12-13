// LVGL 8.3 settings for the station. Everything not named here keeps LVGL's
// default (lv_conf_internal.h).
#pragma once
#define LV_CONF_H

#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

// Memory from the heap (PSRAM where the allocator puts large blocks).
#define LV_MEM_CUSTOM 1
#define LV_MEM_CUSTOM_INCLUDE <stdlib.h>
#define LV_MEM_CUSTOM_ALLOC malloc
#define LV_MEM_CUSTOM_FREE free
#define LV_MEM_CUSTOM_REALLOC realloc

#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "Arduino.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (millis())

#define LV_DISP_DEF_REFR_PERIOD 20
#define LV_INDEV_DEF_READ_PERIOD 20
#define LV_DPI_DEF 160

#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1

// Fonts: generated with Latin-1 by tools/gen_fonts.py.
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_CUSTOM_DECLARE                                                                    \
  LV_FONT_DECLARE(pss_font_16) LV_FONT_DECLARE(pss_font_20) LV_FONT_DECLARE(pss_font_28) \
      LV_FONT_DECLARE(pss_font_56)
#define LV_FONT_DEFAULT &pss_font_20

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

#define LV_USE_KEYBOARD 1
#define LV_USE_TEXTAREA 1
#define LV_USE_LIST 1
#define LV_USE_SPINNER 1
#define LV_USE_MSGBOX 1
#define LV_USE_FLEX 1
