// The load cell behind a NAU7802, read into a WeightFilter.
#pragma once

#include <cstdint>

#include "core/scale_filter.hpp"

namespace pss {

class Scale {
 public:
  bool begin(const Calibration& cal);

  // poll reads a sample when one is ready. Call it often; the NAU7802 makes
  // 40 samples a second.
  void poll(std::uint32_t nowMs);

  [[nodiscard]] bool present() const { return present_; }
  [[nodiscard]] float grams() const { return filter_.grams(); }
  [[nodiscard]] bool steady() const { return filter_.steady(); }

  void tare() { filter_.tare(); }
  bool calibrate(float knownGrams) { return filter_.calibrate(knownGrams); }
  [[nodiscard]] Calibration calibration() const { return filter_.calibration(); }

 private:
  WeightFilter filter_;
  bool present_ = false;
};

}  // namespace pss
