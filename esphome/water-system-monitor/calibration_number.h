#pragma once

#include <cmath>

namespace water_monitor {

// A local, non-optimistic ESPHome template number. Limits are inclusive,
// with the initial value also allowed (e.g. zero to unset calibration).
// scale is the number of integral steps per unit.
class CalibrationNumber {
 public:
  constexpr CalibrationNumber(float initial, float minimum, float maximum, int scale)
      : initial_(initial), minimum_(minimum), maximum_(maximum), scale_(scale), value_(initial) {}

  double value() const { return value_; }

  // Run on the ESPHome loop after the number has loaded its preferences.
  template<typename Number>
  void restore(Number &number) {
    value_ = decimal(valid(number.state) ? number.state : initial_);
    if (number.state != static_cast<float>(value_)) number.publish_state(value_);
  }

  // Call synchronously inside set_action. Return true only for a change.
  // ESPHome 2026.11.2 saves the original request after the action returns,
  // so disable that write on rejection and enable it again on a valid edit.
  template<typename Number>
  bool edit(Number &number, float requested) {
    const bool accepted = valid(requested);
    const double previous = value_;
    if (accepted) value_ = decimal(requested);
    number.set_restore_value(accepted);
    number.publish_state(value_);
    return previous != value_;
  }

 private:
  double decimal(float x) const { return std::round(double(x) * scale_) / scale_; }

  bool valid(float x) const {
    // Compare the nearest decimal step in the API's float representation.
    // A direct integrality test on x * scale can reject valid decimals.
    return x == initial_ || (x >= minimum_ && x <= maximum_ && static_cast<float>(decimal(x)) == x);
  }

  const float initial_, minimum_, maximum_;
  const int scale_;
  double value_;
};

}  // namespace water_monitor
