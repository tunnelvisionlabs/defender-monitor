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
    distance_m_ = NAN;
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

  // Consume each local Radar Distance report exactly once, including NaN
  // for loss. A held check supplies no observation. A gap between checks
  // can restart a series without an intervening unavailable publication.
  void observe(float metres, uint64_t now, bool starts_series) {
    const bool supported = metres >= 0.15f && metres <= 40.0f;
    const bool baseline = starts_series || !std::isfinite(level_.relative_gallons) ||
                          (level_.observed_at_ms && now < *level_.observed_at_ms);
    const float previous = distance_m_;
    distance_m_ = supported ? metres : NAN;
    if (supported) level_.observed_at_ms = now;
    else level_.observed_at_ms.reset();
    calculate();
    if (!std::isfinite(level_.relative_gallons)) {
      level_.moved_at_ms.reset();
    } else if (baseline) {
      ++level_.series;
      level_.moved_at_ms.reset();
    } else if (metres != previous) {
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
    if (!empty_.value() || !scale_.value() || !std::isfinite(distance_m_)) {
      level_.available_gallons = level_.relative_gallons = NAN;
      return;
    }
    // The radar publishes float metres. Recover a whole mm only if
    // publishing it would yield exactly this float. Keep all distinct
    // fractional reports, including the nearest float on either side.
    const double mm = 1000.0 * distance_m_;
    const double whole = std::round(mm);
    const double distance = static_cast<float>(whole) / 1000.0f == distance_m_ ? whole : mm;
    const double signed_volume = (empty_.value() - distance) * steps / divisor;
    level_.relative_gallons = signed_volume;
    level_.available_gallons = signed_volume > 0 ? signed_volume : 0;
  }

  CalibrationNumber empty_{0, 150, 40000, 1};
  CalibrationNumber scale_{0, 0, 100, 10000};
  float distance_m_ = NAN;
  TankLevel level_;
};

inline TankVolume &tank_volume() {
  static TankVolume tank;
  return tank;
}

}  // namespace water_monitor
