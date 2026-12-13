#include "hal/scale.hpp"

#include <Adafruit_NAU7802.h>
#include <Wire.h>

#include "hal/board.hpp"

namespace pss {
namespace {
Adafruit_NAU7802 adc;
}

bool Scale::begin(const Calibration& cal) {
  filter_.setCalibration(cal);

  if (!Wire.begin(board::scale_sda, board::scale_scl, 400000)) return false;
  if (!adc.begin(&Wire)) return false;

  adc.setLDO(NAU7802_3V0);
  adc.setGain(NAU7802_GAIN_128);
  adc.setRate(NAU7802_RATE_40SPS);

  // Let the ADC settle, then calibrate its internal offset once.
  for (int i = 0; i < 10; ++i) {
    while (!adc.available()) delay(1);
    adc.read();
  }
  present_ = adc.calibrate(NAU7802_CALMOD_INTERNAL) && adc.calibrate(NAU7802_CALMOD_OFFSET);
  return present_;
}

void Scale::poll(std::uint32_t nowMs) {
  if (!present_ || !adc.available()) return;
  filter_.add(adc.read(), nowMs);
}

}  // namespace pss
