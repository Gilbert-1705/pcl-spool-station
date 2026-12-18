#include "hal/scale.hpp"

#include <Adafruit_NAU7802.h>
#include <Arduino.h>
#include <Wire.h>

#include <cstdint>

#include "hal/board.hpp"

namespace pss {
namespace {
Adafruit_NAU7802 adc;

constexpr std::uint8_t kAddr = 0x2A;
constexpr std::uint8_t kPuCtrl = 0x00;
constexpr std::uint8_t kRevision = 0x1F;

// readRegister reads one register straight off the bus, for the log; -1 when
// the chip does not answer.
int readRegister(std::uint8_t reg) {
  Wire.beginTransmission(kAddr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return -1;
  if (Wire.requestFrom(kAddr, static_cast<std::uint8_t>(1)) != 1) return -1;
  return Wire.read();
}

// startPlain brings the chip up step by step when the library's begin()
// refused it, and names the step that fails. The library also wants the low
// nibble of the revision register to be 0xF; some NAU7802 boards answer
// otherwise and still measure, so the revision is only logged.
bool startPlain() {
  const int pu = readRegister(kPuCtrl);
  const int rev = readRegister(kRevision);
  if (pu < 0 || rev < 0) {
    // begin() stops before it sets up its registers only when nothing
    // answers; then the library's own calls below must not run.
    Serial.println("[scale] no answer at 0x2A");
    return false;
  }
  Serial.printf("[scale] PU_CTRL 0x%02X, revision 0x%02X\n", pu, rev);
  if (!adc.reset()) {
    Serial.println("[scale] reset: power-up ready bit not set");
    delay(50);
    if (!adc.reset()) return false;
  }
  if (!adc.enable(true)) {
    Serial.println("[scale] enable: not ready after power-up");
    return false;
  }
  Serial.printf("[scale] started without the revision check (PU_CTRL 0x%02X)\n", readRegister(kPuCtrl) & 0xFF);
  return true;
}
}

bool Scale::begin(const Calibration& cal) {
  filter_.setCalibration(cal);

  if (!Wire.begin(board::scale_sda, board::scale_scl, 400000)) {
    Serial.println("[scale] I2C bus did not start");
    return false;
  }
  if (!adc.begin(&Wire)) {
    Serial.println("[scale] library start refused the NAU7802, starting it step by step");
    if (!startPlain()) return false;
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
