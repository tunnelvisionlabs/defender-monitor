#pragma once

#include <cstdint>
#include <optional>

#include "calibration_number.h"

namespace water_monitor {

// Latest local level in US gallons. NaN means unknown. A series starts with
// a baseline after boot, changed geometry, or loss of filtered support.
// Times are monotonic ms since boot. Only distinct levels in the same series
// establish movement. A refresh advances the observation time alone.
struct TankLevel {
  double relative_gallons = NAN, available_gallons = NAN, gallons_per_mm = NAN;
  std::optional<uint64_t> observed_at_ms, moved_at_ms;
  uint32_t revision = 0, series = 0;
};

// One vertical, constant-area tank. All calls run synchronously on the
// ESPHome loop. The returned view belongs to the tank and changes in place.
class TankVolume {
 public:
  enum class Setting { EmptyMm, GallonsPerInch };

  const TankLevel &level() const { return level_; }
  // Accepted calibration in the number controls' units, zero if unset.
  double empty_mm() const { return empty_.value(); }
  double gallons_per_inch() const { return scale_.value(); }

  // Restore independently after both template numbers load. No distance
  // survives a reboot, even when both settings are already configured.
  template<typename Number>
  void restore(Number &empty, Number &scale) {
    empty_.restore(empty);
    scale_.restore(scale);
    distance_mm_ = NAN;
    level_ = {};
    calculate();
  }

  // An accepted change reuses the supported observation at its original
  // time. Return true when both entities must be republished together.
  template<typename Number>
  bool edit(Number &number, Setting setting, float value) {
    auto &field = setting == Setting::EmptyMm ? empty_ : scale_;
    if (!field.edit(number, value)) return false;
    ++level_.revision;
    level_.moved_at_ms.reset();
    calculate();
    if (std::isfinite(level_.relative_gallons)) ++level_.series;
    return true;
  }

  // For callers with only float metres, recover whole mm and the 1/50 mm
  // steps of a 5 s mean at 10 Hz only if they reproduce the exact input.
  // Adjacent floats must remain distinct at empty and refill thresholds.
  void observe(float metres, uint64_t now, bool starts_series) {
    const double mean_mm = std::round(50000.0 * metres) / 50.0;
    observe_mm(static_cast<float>(mean_mm / 1000) == metres ? mean_mm : 1000.0 * metres,
               now, starts_series);
  }

  // Consume each new local report in mm before conversion to float metres.
  // NaN or a distance outside 150–40000 mm means loss. Hold checks supply
  // no observation. A gap can start a new series even without a loss report.
  void observe_mm(double mm, uint64_t now, bool starts_series) {
    const bool supported = mm >= 150 && mm <= 40000;
    const bool baseline = starts_series || !std::isfinite(level_.relative_gallons) ||
                          (level_.observed_at_ms && now < *level_.observed_at_ms);
    const double previous = distance_mm_;
    distance_mm_ = supported ? mm : NAN;
    if (supported) level_.observed_at_ms = now;
    else level_.observed_at_ms.reset();
    calculate();
    if (!std::isfinite(level_.relative_gallons)) {
      level_.moved_at_ms.reset();
    } else if (baseline) {
      ++level_.series;
      level_.moved_at_ms.reset();
    } else if (mm != previous) {
      level_.moved_at_ms = now;
    }
  }

  template<typename Sensor>
  void publish(Sensor &available, Sensor &relative) const {
    available.publish_state(level_.available_gallons);
    relative.publish_state(level_.relative_gallons);
  }

 private:
  void calculate() {
    // A scale step is 0.0001 gal/in. Keep the numerator integral for
    // whole-mm levels so a decimal threshold and its volume round alike.
    const double steps = std::round(scale_.value() * 10000);
    constexpr double divisor = 254000;  // 25.4 mm/in × 10000 steps per gal/in.
    level_.gallons_per_mm = steps > 0 ? steps / divisor : NAN;
    if (!empty_.value() || !scale_.value() || !std::isfinite(distance_mm_)) {
      level_.available_gallons = level_.relative_gallons = NAN;
      return;
    }
    const double signed_volume = (empty_.value() - distance_mm_) * steps / divisor;
    level_.relative_gallons = signed_volume;
    level_.available_gallons = signed_volume > 0 ? signed_volume : 0;
  }

  CalibrationNumber empty_{0, 150, 40000, 1};
  CalibrationNumber scale_{0, 0, 100, 10000};
  double distance_mm_ = NAN;
  TankLevel level_;
};

inline TankVolume &tank_volume() {
  static TankVolume tank;
  return tank;
}

}  // namespace water_monitor
