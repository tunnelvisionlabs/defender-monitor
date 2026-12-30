#pragma once

#include "water_demand.h"

namespace comparison {

struct Clock {
  const char *status;
  double minutes = NAN;
};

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
  constexpr Clock unavailable{"source_unavailable"}, empty{"empty", 0},
      quiet{"no_recent_level_change"}, collecting{"establishing_estimate"},
      uncertain{"demand_uncertain"}, stable{"approximately_balanced"},
      covered{"no_projected_depletion"};

  const bool supported = std::isfinite(gallons) && gallons >= 0 && phase != RatePhase::Unknown &&
                         rate.evidence != RateEvidence::PhaseUnknown &&
                         rate.evidence != RateEvidence::SourceUnavailable;
  const auto demand = estimate_demand(rate, supported ? phase : RatePhase::Unknown,
                                      RefillProgress::Clear, production, uncertainty);
  if (gallons == 0) return {demand, empty, empty};
  if (!supported) return {demand, unavailable, unavailable};
  if (rate.evidence == RateEvidence::QuietIdle) return {demand, quiet, quiet};

  const bool running = phase == RatePhase::Running;
  const bool off = phase == RatePhase::Off;
  const bool mixed = rate.evidence == RateEvidence::CrossesTransition;
  const double q = rate.gpm;
  if (!rate.measured() || !std::isfinite(q))
    return {demand, collecting, mixed || (!running && !off) ? uncertain : collecting};

  // Current discharge already includes any production. Only an off-only
  // draw gets credit for a future start at the reference volume.
  const auto in_band = [=](double flow) {
    return std::abs(std::round(flow * 1e6) / 1e6) <= balance;
  };
  Clock primary = covered;
  if (running && in_band(q)) {
    primary = stable;
  } else if (q > 0 && off && !mixed && gallons > start) {
    const double residual = q - production;
    if (in_band(residual)) primary = stable;
    else if (residual <= 0) primary = {"no_projected_depletion_if_refill_starts"};
    else primary = {"expected_refill", (gallons - start) / q + start / residual};
  } else if (q > 0) {
    primary = {"at_current_discharge", gallons / q};
  }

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
