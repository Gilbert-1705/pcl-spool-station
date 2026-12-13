// PCL Spool Station: a filament scale with an NFC reader for Prusa Connect
// Local. The worker task (app.cpp) does the work; loop() draws.
#include <Arduino.h>

#include "app/app.hpp"
#include "ui/ui.hpp"

void setup() {
  Serial.begin(115200);
  pss::appStart();
  pss::uiBegin();
}

void loop() {
  pss::uiLoop();
  delay(5);
}
