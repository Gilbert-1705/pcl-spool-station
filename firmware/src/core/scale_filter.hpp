// Turns raw load cell counts into grams the screen can show: tare,
// calibration factor, a median over the last readings against spikes, and a
// steadiness test so a weight is booked only once the scale has settled.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace pss {

struct Calibration {
  std::int32_t offset = 0;      // raw counts with nothing on the scale
  float countsPerGram = 420.0F;  // set by calibrating with a known weight
};

class WeightFilter {
 public:
  static constexpr std::size_t kWindow = 9;

  // How far the median may wander, and for how long it must stay within that,
  // before the weight counts as steady.
  static constexpr float kSteadyBandG = 0.6F;
  static constexpr std::uint32_t kSteadyForMs = 1200;

  explicit WeightFilter(Calibration cal = {}) : cal_(cal) {}

  void setCalibration(Calibration cal) {
    cal_ = cal;
    reset();
  }

  [[nodiscard]] Calibration calibration() const { return cal_; }

  void reset() {
    count_ = 0;
    next_ = 0;
    steadySince_ = 0;
    steadyAnchor_ = NAN;
    hasValue_ = false;
  }

  // add takes one raw reading taken at nowMs.
  void add(std::int32_t raw, std::uint32_t nowMs) {
    raws_[next_] = raw;
    next_ = (next_ + 1) % kWindow;
    count_ = std::min(count_ + 1, kWindow);

    const float g = toGrams(medianRaw());
    grams_ = g;
    if (!hasValue_ || std::fabs(g - shown_) > kHoldG) shown_ = std::round(g);
    if (std::fabs(g) < kZeroG) shown_ = 0.0F;
    hasValue_ = true;

    if (std::isnan(steadyAnchor_) || std::fabs(g - steadyAnchor_) > kSteadyBandG) {
      steadyAnchor_ = g;
      steadySince_ = nowMs;
    }

    now_ = nowMs;
  }

  [[nodiscard]] bool hasValue() const { return hasValue_; }

  // grams is the weight to show and book, in whole grams. It moves only
  // when the filtered weight leaves the shown gram by more than kHoldG, so
  // noise of a few tenths does not make the display flicker, and anything
  // under kZeroG reads as 0. Filament is weighed to the gram anyway.
  static constexpr float kHoldG = 0.7F;
  static constexpr float kZeroG = 1.0F;

  [[nodiscard]] float grams() const { return hasValue_ ? shown_ : 0.0F; }

  // rawGrams is the filtered weight before holding and rounding.
  [[nodiscard]] float rawGrams() const { return hasValue_ ? grams_ : 0.0F; }

  [[nodiscard]] bool steady() const {
    return hasValue_ && count_ >= kWindow / 2 && (now_ - steadySince_) >= kSteadyForMs;
  }

  // tare makes the current median the new zero.
  void tare() {
    if (count_ == 0) return;
    cal_.offset = medianRaw();
    reset();
  }

  // calibrate sets the factor so the current median reads knownGrams. It
  // refuses a weight too small to give a sensible factor.
  bool calibrate(float knownGrams) {
    if (count_ == 0 || knownGrams < 50.0F) return false;
    const float counts = static_cast<float>(medianRaw() - cal_.offset);
    const float factor = counts / knownGrams;
    if (std::fabs(factor) < 1.0F) return false;
    cal_.countsPerGram = factor;
    reset();
    return true;
  }

 private:
  [[nodiscard]] std::int32_t medianRaw() const {
    std::array<std::int32_t, kWindow> sorted{};
    std::copy_n(raws_.begin(), count_, sorted.begin());
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count_));
    return sorted[count_ / 2];
  }

  [[nodiscard]] float toGrams(std::int32_t raw) const {
    return static_cast<float>(raw - cal_.offset) / cal_.countsPerGram;
  }

  Calibration cal_;
  std::array<std::int32_t, kWindow> raws_{};
  std::size_t count_ = 0;
  std::size_t next_ = 0;
  float grams_ = 0.0F;
  float shown_ = 0.0F;
  bool hasValue_ = false;
  float steadyAnchor_ = NAN;
  std::uint32_t steadySince_ = 0;
  std::uint32_t now_ = 0;
};

}  // namespace pss
