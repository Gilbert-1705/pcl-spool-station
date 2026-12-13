# Screen simulator: draws the station's screens with the firmware's own UI
# code, LVGL settings and fonts on a PC, and writes them as PNG files.
#
#   make            build and draw every scene into out/
#   make clean      remove the build (keeps the fetched sources)
#
# Needs git, a C/C++ compiler, make, zlib (headers) and, for the fonts, node
# with npx and python3. LVGL and ArduinoJson are fetched at the versions the
# firmware uses and checked against their commits.

FW      := ..
DEPS    := $(FW)/.sim
OUT     := out
LVGL    := $(DEPS)/lvgl
AJ      := $(DEPS)/ArduinoJson
OBJ     := $(DEPS)/obj

LVGL_TAG    := v8.3.11
LVGL_COMMIT := 74d0a816a440eea53e030c4f1af842a94f7ce3d3
AJ_TAG      := v7.4.3
AJ_COMMIT   := 77771d3c07668e01d8f52acb03910c1110bb373f

JOBS    ?= 2
CFLAGS  := -O1 -DLV_CONF_INCLUDE_SIMPLE -I$(FW)/include -Istub
CXXFLAGS:= -std=gnu++17 -O1 -Wall -DLV_CONF_INCLUDE_SIMPLE -I$(FW)/include -Istub -I$(FW)/src -I$(LVGL) -I$(AJ)/src
FONTS   := $(addprefix $(FW)/src/ui/fonts/pss_font_,16.c 20.c 28.c 40.c 56.c)
SRCS    := main.cpp $(FW)/src/ui/ui.cpp $(FW)/src/ui/boot.cpp $(wildcard $(FW)/src/core/*.cpp)

.PHONY: all clean docs
all: $(DEPS)/sim
	rm -rf $(OUT) && mkdir -p $(OUT)
	$(DEPS)/sim $(OUT)

$(LVGL)/.ok:
	rm -rf $(LVGL)
	git -c advice.detachedHead=false clone -q --depth 1 --branch $(LVGL_TAG) https://github.com/lvgl/lvgl.git $(LVGL)
	test "$$(git -C $(LVGL) rev-parse HEAD)" = "$(LVGL_COMMIT)"
	touch $@

$(AJ)/.ok:
	rm -rf $(AJ)
	git -c advice.detachedHead=false clone -q --depth 1 --branch $(AJ_TAG) https://github.com/bblanchon/ArduinoJson.git $(AJ)
	test "$$(git -C $(AJ) rev-parse HEAD)" = "$(AJ_COMMIT)"
	touch $@

$(FONTS):
	cd $(FW) && python3 tools/gen_fonts.py

# LVGL and the fonts, compiled once with the firmware's lv_conf.h.
$(DEPS)/liblvgl.a: $(LVGL)/.ok $(FONTS) $(FW)/include/lv_conf.h
	rm -rf $(OBJ) && mkdir -p $(OBJ)
	find $(LVGL)/src $(FONTS) -name '*.c' | sort | \
	  xargs -P $(JOBS) -I{} sh -c 'cc $(CFLAGS) -I$(LVGL) -c "{}" -o "$(OBJ)/$$(echo "{}" | md5sum | cut -c1-16).o"'
	ar rcs $@ $(OBJ)/*.o

$(DEPS)/sim: $(DEPS)/liblvgl.a $(AJ)/.ok $(SRCS) $(wildcard $(FW)/src/*/*.hpp) stub/Arduino.h
	c++ $(CXXFLAGS) $(SRCS) $(DEPS)/liblvgl.a -lz -o $@

clean:
	rm -rf $(OBJ) $(DEPS)/liblvgl.a $(DEPS)/sim $(OUT)

# The pictures in the documentation (docs/screens), drawn again from this
# simulator: the boot animation and a few screens in English and German.
DOCS    := ../../docs/screens
SHOTS   := setup pairing home spool spools settings about
.PHONY: docs
docs: all
	mkdir -p $(DOCS)/en $(DOCS)/de
	cp $(OUT)/boot-animated.png $(DOCS)/boot.png
	cp $(OUT)/saver.png $(DOCS)/saver.png
	for s in $(SHOTS); do cp $(OUT)/en-$$s.png $(DOCS)/en/$$s.png; cp $(OUT)/de-$$s.png $(DOCS)/de/$$s.png; done
