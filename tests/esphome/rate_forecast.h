#pragma once

#include "reserve_forecast.h"

namespace comparison {

using Clock = water_monitor::Forecast;

struct Projection {
  water_monitor::DemandResult demand;
  Clock primary, no_refill;
};

// Offline comparison only. Each candidate supplies its own phase-qualified
// net rate in US gal/min. Fixtures use sustained running or verified idle
// above the start volume, with no pending request or interruption.
inline Projection project(const water_monitor::RateResult &rate, water_monitor::RatePhase phase,
                          double gallons) {
  using namespace water_monitor;
  constexpr double production = 3, uncertainty = 0.30, balance = 0.30, start = 40;
  constexpr Clock collecting{"establishing_estimate"}, uncertain{"demand_uncertain"},
      stable{"approximately_balanced"}, covered{"no_projected_depletion"};
  const ReserveInput in{gallons, rate, phase, RefillProgress::Clear, production, balance};
  const auto primary = forecast_reserve(in, start, 15);
  const auto demand = estimate_demand(rate, in.supported() ? phase : RatePhase::Unknown,
                                      RefillProgress::Clear, production, uncertainty);
  if (gallons == 0 || !in.supported() || rate.evidence == RateEvidence::QuietIdle)
    return {demand, primary, primary};

  const bool running = phase == RatePhase::Running;
  const bool off = phase == RatePhase::Off;
  const bool mixed = rate.evidence == RateEvidence::CrossesTransition;
  const double q = rate.gpm;
  if (!rate.measured() || !std::isfinite(q))
    return {demand, primary, mixed || (!running && !off) ? uncertain : collecting};

  const auto in_band = [=](double flow) {
    return std::abs(std::round(flow * 1e6) / 1e6) <= balance;
  };

  // The displayed zero obscures small residuals. Use the original inference
  // once, without adding production a second time.
  Clock no_refill = uncertain;
  const double draw = running ? demand.inferred_gpm : demand.gpm;
  if (draw == 0) no_refill = covered;
  else if (running && draw >= -uncertainty && in_band(draw)) no_refill = stable;
  else if (draw > 0) no_refill = {"depleting", gallons / draw};
  return {demand, primary, no_refill};
}

}  // namespace comparison
