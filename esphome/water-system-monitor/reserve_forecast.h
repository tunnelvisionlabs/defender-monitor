#pragma once

#include "water_demand.h"

namespace water_monitor {

// One local decision. Minutes are unrounded, NaN when no finite duration
// applies, and zero only for verified empty. Status strings have static life.
struct Forecast {
  const char *status = "source_unavailable";
  double minutes = NAN;

  // Called on the monitor loop. The API can deliver the two states in
  // either order. Explicit NaN also clears a former duration on reconnect.
  template<typename Sensor, typename Text>
  void publish(Sensor &time, Text &reason) const {
    const float value = minutes;
    if (!time.has_state() || (time.state != value &&
        !(std::isnan(time.state) && std::isnan(value)))) time.publish_state(value);
    if (!reason.has_state() || reason.state != status) reason.publish_state(status);
  }
};

// Use one evaluation of Available Water, the primary fit, and local
// supervision. Rates are US gal/min, positive for net loss. An interrupted
// cycle can still have confirmed off pressure after the low return.
struct ReserveInput {
  double gallons;
  RateResult rate;
  RatePhase phase;
  RefillProgress progress;
  double production_gpm, balance_gpm;
  bool interrupted = false;

  bool supported() const {
    return std::isfinite(gallons) && gallons >= 0 && phase != RatePhase::Unknown &&
           rate.evidence != RateEvidence::PhaseUnknown &&
           rate.evidence != RateEvidence::SourceUnavailable;
  }

  // Verified empty takes precedence even when pressure has been lost.
  std::optional<Forecast> common_result() const {
    if (gallons == 0) return Forecast{"empty", 0};
    if (!supported()) return Forecast{};
    if (rate.evidence == RateEvidence::QuietIdle) return Forecast{"no_recent_level_change"};
    return std::nullopt;
  }
};

// Delay is an assumption in seconds from each evaluation. It never
// advances a refill deadline or changes the measured discharge.
inline Forecast forecast_reserve(const ReserveInput &in, double start_gal, double delay_s) {
  const double v = in.gallons, q = in.rate.gpm, band = in.balance_gpm;
  if (auto result = in.common_result()) return *result;
  if (!in.rate.measured() || !std::isfinite(q)) return {"establishing_estimate"};

  const auto balanced = [band](double flow) {
    return band > 0 && std::abs(std::round(flow * 1e6) / 1e6) <= band;
  };
  if (in.phase == RatePhase::Running) {
    if (!(band >= 0 && band <= 1)) return {};
    if (balanced(q)) return {"approximately_balanced"};
  }
  if (q <= 0) return {"no_projected_depletion"};

  const Forecast measured{"at_current_discharge", v / q};
  if (in.phase != RatePhase::Off || in.rate.evidence != RateEvidence::CurrentPhase ||
      in.interrupted) return measured;

  double wait;
  if (in.progress == RefillProgress::Pending) {
    if (!(delay_s >= 0 && delay_s <= 600)) return {};
    wait = delay_s / 60;
  } else if (in.progress == RefillProgress::Clear) {
    if (!std::isfinite(start_gal) || start_gal <= 0) return {};
    if (v <= start_gal) return measured;
    wait = (v - start_gal) / q;
  } else {
    return measured;
  }
  // Empty at the assumed start is already too late, even if production
  // would otherwise cover the entire draw.
  if (wait >= measured.minutes) return measured;
  if (!std::isfinite(in.production_gpm) || in.production_gpm <= 0 ||
      !(band >= 0 && band <= 1)) return {};
  const double loss = q - in.production_gpm;
  if (balanced(loss)) return {"approximately_balanced"};
  if (loss <= 0) return {"no_projected_depletion_if_refill_starts"};
  return {"expected_refill", wait + (v - q * wait) / loss};
}

// Estimate time at the current household draw if production stopped now.
// Supply the demand result and uncertainty in US gal/min from the same
// evaluation. Its running residual already includes production once.
inline Forecast forecast_without_refill(const ReserveInput &in, const DemandResult &demand,
                                        double uncertainty_gpm) {
  if (auto result = in.common_result()) return *result;
  const bool off = in.phase == RatePhase::Off;
  constexpr Forecast uncertain{"demand_uncertain"};
  if ((!off && in.phase != RatePhase::Running) ||
      in.rate.evidence == RateEvidence::CrossesTransition ||
      in.progress == RefillProgress::InterruptionGrace ||
      (off && in.progress == RefillProgress::Unverified) ||
      (in.interrupted && in.progress != RefillProgress::Overdue)) return uncertain;
  if (!in.rate.measured() || !std::isfinite(in.rate.gpm)) return {"establishing_estimate"};

  // Use the signed residual before the demand display's zero allowance.
  // A larger balance band cannot legitimize an implausible negative draw.
  const double draw = off ? in.rate.gpm : demand.inferred_gpm;
  if (!off && (!std::isfinite(draw) || !(in.production_gpm > 0) ||
               !std::isfinite(in.production_gpm) || !(uncertainty_gpm >= 0 && uncertainty_gpm <= 1) ||
               !(in.balance_gpm >= 0 && in.balance_gpm <= 1))) return {};
  if (draw < (off ? 0 : -uncertainty_gpm)) return uncertain;
  if (draw == 0) return {"no_projected_depletion"};
  if (!off && std::abs(draw) <= std::max(uncertainty_gpm, in.balance_gpm))
    return {"approximately_balanced"};
  return {"depleting", in.gallons / draw};
}

class ReserveForecast {
 public:
  CalibrationNumber delay{15, 0, 600, 1}, balance{0.30f, 0, 1, 20};

  // Poll once per sampler pass using local uptime in ms. This also
  // advances demand and rate expiry. Settings can force a fresh decision
  // without adding a level observation. Publish when this returns true.
  bool poll(WaterDemand &demand, uint64_t now, const TankLevel &level, RatePhase phase,
            uint32_t attempt, uint64_t phase_at, RefillProgress progress, double start_gal,
            bool interrupted = false) {
    const bool changed = delay.value() != delay_s_ || balance.value() != band_ ||
                         start_gal != start_ || interrupted != interrupted_;
    if (!demand.poll(now, level, phase, attempt, phase_at, progress, changed)) return false;
    delay_s_ = delay.value();
    band_ = balance.value();
    start_ = start_gal;
    interrupted_ = interrupted;
    const ReserveInput in{level.available_gallons, demand.rates().result(), phase, progress,
                          demand.production_gpm(), band_, interrupted};
    primary_ = forecast_reserve(in, start_, delay_s_);
    without_refill_ = forecast_without_refill(in, demand.result(), demand.uncertainty_gpm());
    return true;
  }

  // Borrow until the next poll.
  const Forecast &primary() const { return primary_; }
  const Forecast &without_refill() const { return without_refill_; }

 private:
  Forecast primary_, without_refill_;
  double delay_s_ = NAN, band_ = NAN, start_ = NAN;
  bool interrupted_ = false;
};

inline ReserveForecast &reserve_forecast() {
  static ReserveForecast forecast;
  return forecast;
}

}  // namespace water_monitor
