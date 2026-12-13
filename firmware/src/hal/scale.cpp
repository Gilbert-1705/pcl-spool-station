#include "hal/scale.hpp"

#include <Adafruit_NAU7802.h>
#include <Arduino.h>
#include <Wire.h>

#include <cstdint>

#include "hal/board.hpp"

namespace pss {
namespace {
Adafruit_NAU7802 adc;
}

bool Scale::begin(const Calibration& cal) {
  filter_.setCalibration(cal);

  if (!Wire.begin(board::scale_sda, board::scale_scl, 400000)) {
    Serial.println("[scale] I2C bus did not start");
    return false;
  }
  if (!adc.begin(&Wire)) {
    Serial.println("[scale] NAU7802 does not answer as one (address 0x2A, revision)");
    return false;
  }

  adc.setLDO(NAU7802_3V0);
  adc.setGain(NAU7802_GAIN_128);
  adc.setRate(NAU7802_RATE_40SPS);

  // Let the ADC settle, but never wait for ever on a chip that stops talking.
  int settled = 0;
  for (std::uint32_t start = millis(); settled < 10 && millis() - start < 2000;) {
    if (adc.available()) {
      adc.read();
      ++settled;
    } else {
      delay(1);
    }
  }
  if (settled < 10) Serial.printf("[scale] only %d readings while settling\n", settled);

  // The internal and offset calibration may fail on a first try (Adafruit's
  // own example retries). A failed one is logged, not taken for a missing
  // scale: the readings work without it, tare sets the zero anyway.
  for (const NAU7802_Calibration mode : {NAU7802_CALMOD_INTERNAL, NAU7802_CALMOD_OFFSET}) {
    bool done = false;
    for (int attempt = 0; attempt < 3 && !done; ++attempt) {
      done = adc.calibrate(mode);
      if (!done) delay(100);
    }
    if (!done) Serial.printf("[scale] calibration mode %d failed three times\n", static_cast<int>(mode));
  }
  present_ = true;
  return true;
}

void Scale::poll(std::uint32_t nowMs) {
  if (!present_ || !adc.available()) return;
  filter_.add(adc.read(), nowMs);
}

}  // namespace pss
