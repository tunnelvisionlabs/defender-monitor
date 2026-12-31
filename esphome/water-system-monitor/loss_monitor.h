#pragma once

#include "loss_window.h"
#include "refill_watch.h"

namespace water_monitor {

// Call after refill supervision on every local sampler pass, whether or
// not an API client is present. A brief disqualification between one-second
// checks must break continuity even when the same level returns.
class LossMonitor {
 public:
  std::optional<LossCandidate> update(uint64_t now, const TankLevel &level,
                                      const PressureDiagnostics &pressure,
                                      const RefillCycle &cycle, const RefillWatch &watch) {
    const auto sampled = pressure.last_sample_ms();
    if (now < previous_ms_ || pressure.boot_id() != boot_ ||
        sampled - pressure_ms_ > PressureLoop::kFreshMs ||
        level.revision != revision_ || level.series != series_) window_.reset();
    const bool report = level.observed_at_ms != observation_;
    previous_ms_ = now;
    pressure_ms_ = sampled;
    boot_ = pressure.boot_id();
    revision_ = level.revision;
    series_ = level.series;
    observation_ = level.observed_at_ms;

    // Off alone includes a failed attempt that has returned to low
    // pressure. Quiet measurement requires resolved, ordinary idle.
    if (pressure.phase() != PressureDiagnostics::Phase::Idle ||
        pressure.rate_phase(now) != RatePhase::Off || !(pressure.sample_psi() <= 15) ||
        cycle.result().state != OperatingState::Idle || watch.progress() != RefillProgress::Clear ||
        !observation_ || *observation_ > now || !std::isfinite(level.available_gallons)) {
      window_.reset();
      return {};
    }
    if (!report && now < window_.next_check_ms()) return {};
    return window_.observe(now, level.available_gallons, level.gallons_per_mm);
  }

  // Only the current observations are public here. A reset explicitly
  // reports inactive and zero elapsed minutes, even before a first fit.
  template<typename Binary, typename Sensor>
  void publish(Binary &active, Sensor &minutes) const {
    if (!active.has_state() || active.state != window_.active()) active.publish_state(window_.active());
    const float value = window_.minutes();
    if (!minutes.has_state() || minutes.state != value) minutes.publish_state(value);
  }

 private:
  LossWindow window_;
  std::optional<uint64_t> observation_;
  uint64_t previous_ms_ = 0, pressure_ms_ = 0;
  uint32_t boot_ = 0, revision_ = 0, series_ = 0;
};

inline LossMonitor &loss_monitor() {
  static LossMonitor monitor;
  return monitor;
}

}  // namespace water_monitor
