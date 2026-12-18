# Screen simulator

Draws the station's screens on a PC with the firmware's own UI code
(`src/ui/ui.cpp`), LVGL settings (`include/lv_conf.h`) and fonts, and writes
each one as a 480 × 320 PNG file. It is the quick way to look at a screen
before flashing, and to compare screens after a change.

```sh
cd firmware/sim
make            # out/en-<scene>.png and out/de-<scene>.png
```

Needs git, a C/C++ compiler, make, zlib headers (`zlib1g-dev`), python3 and
node with npx (for the fonts, as in the firmware build). LVGL v8.3.11 and
ArduinoJson v7.4.3 are fetched into `firmware/.sim/` and checked against their
commits.

The scenes are in `main.cpp`: the boot screen (`boot-50`, `boot-100`), setup, pairing, home, home without scale, home without server,
a chosen spool, the spool list, empty weights, settings, settings with the
keyboard, language and look, and the screen saver (`saver`). All data in them is made up; addresses come from
the documentation range `192.0.2.0/24`.

What it does not show: the touch input, the scale, NFC and the network. The
worker (`src/app/`) is replaced by the scene's View and Status.
