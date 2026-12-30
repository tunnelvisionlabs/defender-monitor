#pragma once

#include <cmath>
#include <cstdint>
#include <limits>

namespace water_monitor {

// Gate outward reporting, not acquisition. Refresh valid values periodically,
// report changes relative to the last sent value, and never hide loss or
// recovery of valid data behind a reporting interval.
class NumericReportGate {
 public:
  explicit NumericReportGate(uint32_t refresh_ms,
                             float delta = std::numeric_limits<float>::infinity())
      : refresh_ms_(refresh_ms), delta_(delta) {}

  // A forced transition also becomes the reference for the next delta check.
  bool should_publish(float value, uint32_t now, bool force = false) {
    const bool valid = std::isfinite(value);
    if (!force && published_ && valid == valid_) {
      if (!valid) {
        return false;
      }
      if (now - last_publish_ < refresh_ms_ &&
          std::fabs(value - last_value_) < delta_) {
        return false;
      }
    }
    published_ = true;
    valid_ = valid;
    last_value_ = value;
    last_publish_ = now;
    return true;
  }

 private:
  const uint32_t refresh_ms_;
  const float delta_;
  bool published_ = false;
  bool valid_ = false;
  uint32_t last_publish_ = 0;
  float last_value_ = NAN;
};

}  // namespace water_monitor
