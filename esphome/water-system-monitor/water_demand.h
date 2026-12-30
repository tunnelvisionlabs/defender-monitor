#pragma once

#include "rate_monitor.h"

namespace water_monitor {

// Off-state history comes from local refill supervision. Pressure alone
// cannot establish that a request is clear or that a grace period ended.
enum class RefillProgress { Unverified, Clear, Pending, Overdue, InterruptionGrace };

struct DemandResult {
  double gpm = NAN;
  std::optional<bool> production_assumed;
  // Running inference before the zero allowance, even for an implausible
  // fill. NaN when production could not be inferred from this interval.
  double inferred_gpm = NAN;
};

// Supply the live rate and pressure from the same evaluation. All rates
// are US gal/min. A quiet display zero carries no measured flow.
inline DemandResult estimate_demand(const RateResult &rate, RatePhase phase,
                                    RefillProgress progress, double production, double uncertainty) {
  if (progress == RefillProgress::InterruptionGrace ||
      (phase == RatePhase::Off && progress == RefillProgress::Unverified)) return {};
  if (phase == RatePhase::Off && progress == RefillProgress::Clear &&
      rate.evidence == RateEvidence::QuietIdle) return {0, false};
  if (!rate.measured() || rate.evidence != RateEvidence::CurrentPhase ||
      !std::isfinite(rate.gpm)) return {};
  if (phase == RatePhase::Off && rate.gpm >= 0) return {rate.gpm, false};
  if (phase != RatePhase::Running || !(production >= 0.05 && production <= 30) ||
      !(uncertainty >= 0 && uncertainty <= 1)) return {};

  const double inferred = std::round((rate.gpm + production) * 1e6) / 1e6;
  if (inferred < -uncertainty) return {NAN, std::nullopt, inferred};
  return {inferred > uncertainty ? inferred : 0, true, inferred};
}

// Called on the monitor loop. A setting edit schedules a fresh evaluation
// of expiry and demand, preserving the original observations and attempt.
class WaterDemand {
 public:
  enum class Setting { Production, Uncertainty };

  template<typename Number>
  void restore(Number &production, Number &uncertainty) {
    production_.restore(production);
    uncertainty_.restore(uncertainty);
    changed_ = true;
  }

  template<typename Number>
  void edit(Number &number, Setting setting, float value) {
    auto &field = setting == Setting::Production ? production_ : uncertainty_;
    if (field.edit(number, value)) changed_ = true;
  }

  bool poll(uint64_t now, const TankLevel &level, RatePhase phase, uint32_t attempt,
            uint64_t phase_at, RefillProgress progress, bool reevaluate = false) {
    if (!rates_.poll(now, level, phase, attempt, phase_at, progress == RefillProgress::Clear,
                     reevaluate || changed_ || progress != progress_)) return false;
    changed_ = false;
    progress_ = progress;
    result_ = estimate_demand(rates_.result(), phase, progress, production_.value(),
                              uncertainty_.value());
    return true;
  }

  const RateMonitor &rates() const { return rates_; }
  const DemandResult &result() const { return result_; }
  double production_gpm() const { return production_.value(); }
  double uncertainty_gpm() const { return uncertainty_.value(); }

  template<typename Sensor, typename Binary>
  void publish(Sensor &demand, Binary &assumed) const {
    const float value = result_.gpm;
    if (!demand.has_state() || (demand.state != value &&
        !(std::isnan(value) && std::isnan(demand.state)))) demand.publish_state(value);
    // Invalidating clears has_state(), but the cached bit can survive.
    if (!result_.production_assumed) {
      if (assumed.has_state()) assumed.invalidate_state();
    } else if (!assumed.has_state() || assumed.state != *result_.production_assumed) {
      assumed.publish_state(*result_.production_assumed);
    }
  }

 private:
  CalibrationNumber production_{3, 0.05f, 30, 20}, uncertainty_{0.30f, 0, 1, 20};
  RateMonitor rates_;
  DemandResult result_;
  RefillProgress progress_ = RefillProgress::Unverified;
  bool changed_ = false;
};

inline WaterDemand &water_demand() {
  static WaterDemand demand;
  return demand;
}

}  // namespace water_monitor
