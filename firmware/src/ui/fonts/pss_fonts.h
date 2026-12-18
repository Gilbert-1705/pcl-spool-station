// The fonts tools/gen_fonts.py generates at build time: Montserrat Medium with
// Latin-1 and LVGL's symbols, and a large digits-only face for the weight.
#pragma once

#include <lvgl.h>

// A tag (Font Awesome U+F02B), for a tag on the reader. LVGL has no symbol for it.
#define PSS_SYMBOL_TAG "\xEF\x80\xAB"

LV_FONT_DECLARE(pss_font_16)
LV_FONT_DECLARE(pss_font_20)
LV_FONT_DECLARE(pss_font_28)
LV_FONT_DECLARE(pss_font_56)
LV_FONT_DECLARE(pss_font_40)
