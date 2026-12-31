#pragma once

#include <cmath>
#include <cstdint>
#include <optional>

#include "calibration_number.h"
#include "reporting_gate.h"

namespace water_monitor {

// The 758II-111 recorder covers 0–50 µS/cm over 0–10 V. Near-zero
// voltage cannot establish that the recorder is powered.
class MyronRecorder {
 public:
  // Call on the ESPHome loop with reconstructed terminal volts (NaN on
  // timeout) and monotonic ms. Return µS/cm, NaN on loss, or no publication.
  std::optional<float> report(float volts, uint32_t now) {
    const float conductivity = volts > 0.005f && volts <= 10.0f ? volts * 5.0f : NAN;
    if (!gate_.should_publish(conductivity, now)) return std::nullopt;
    return conductivity;
  }

 private:
  NumericReportGate gate_{60000, 0.5f};
};

struct TdsEstimate {
  CalibrationNumber factor{0.55f, 0.01f, 1.0f, 100};

  // Use the local sensor's current µS/cm, including NaN before its first
  // report or after loss. Retain no second copy that an edit could revive.
  float ppm(float conductivity) const {
    if (!std::isfinite(conductivity) || conductivity < 0) return NAN;
    return conductivity * factor.value();
  }
};

inline TdsEstimate &tds_estimate() {
  static TdsEstimate tds;
  return tds;
}

}  // namespace water_monitor
