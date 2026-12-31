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
  const ReserveInput in{gallons, rate, phase, RefillProgress::Clear, production, balance};
  const auto demand = estimate_demand(rate, in.supported() ? phase : RatePhase::Unknown,
                                      RefillProgress::Clear, production, uncertainty);
  return {demand, forecast_reserve(in, start, 15), forecast_without_refill(in, demand, uncertainty)};
}

}  // namespace comparison
