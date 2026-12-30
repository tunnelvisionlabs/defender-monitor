#pragma once

#include "tank_rate.h"

namespace comparison {

struct Comparison {
  water_monitor::RateResult distance, hybrid;
  bool selected;
  const char *reason;
};

// Offline only. Use the fit and retained observations from the same update.
// Travel in mm and calibration in US gal/in determine the target in gallons.
// Both alternatives inherit the primary endpoint and expiry. Use selected to
// label hybrid distance results without extending the production method enum.
inline Comparison compare_distance(const water_monitor::TankRate &history,
                                   const water_monitor::RateResult &primary,
                                   double gallons_per_inch, int travel_mm = 41, int max_s = 90) {
  using Evidence = water_monitor::RateEvidence;
  const auto fallback = [&](const char *reason) {
    water_monitor::RateResult missing;
    if (primary.evidence != Evidence::SourceUnavailable) missing.evidence = Evidence::Collecting;
    return Comparison{missing, primary, false, reason};
  };
  if (!(gallons_per_inch > 0 && gallons_per_inch <= 100)) return fallback("geometry");
  if (travel_mm < 10 || travel_mm > 120 || max_s < 20 || max_s > 300 || max_s % 5)
    return fallback("settings");
  if (!primary.measured() || !std::isfinite(primary.gpm)) return fallback("no_fit");
  if (!primary.gpm) return fallback("zero");
  if (history.size() < 3) return fallback("history");
  const auto *points = history.points();
  const auto &last = points[history.size() - 1];
  if (last.at_ms != history.endpoint_ms()) return fallback("endpoint");

  const double target = travel_mm * gallons_per_inch / 25.4;
  const double sign = primary.gpm > 0 ? 1 : -1;
  constexpr double eps = 1e-10;  // Roundoff in differences of calibrated levels.
  double age = 0, distance = 0, peak = 0, d20 = NAN, d40 = NAN;
  bool interior = false;
  for (size_t i = history.size() - 1; i > 0; --i) {
    const auto &p = points[i - 1];
    if (points[i].at_ms <= p.at_ms || points[i].at_ms - p.at_ms > 20000)
      return fallback("gap");
    const double older = (last.at_ms - p.at_ms) / 1000.0;
    const double d = sign * (p.gallons - last.gallons);
    if (peak - d > 0.33 + eps) return fallback("retreat");
    peak = std::max(peak, d);
    const auto interpolate = [&](double t) {
      return distance + (d - distance) * (t - age) / (older - age);
    };
    if (age < 20 && older >= 20) d20 = interpolate(20);
    if (age < 40 && older >= 40) d40 = interpolate(40);

    if (d > distance && d >= target - 1e-6) {
      // Equality within a microgallon ends at the actual sample. Never
      // extrapolate past it, even when the sample just misses the target.
      const double span = std::abs(d - target) <= 1e-6 ? older :
          age + (older - age) * (target - distance) / (d - distance);
      const double rounded = std::round(span * 1e5) / 1e5;
      if (rounded < 20) return fallback("short");
      if (rounded > max_s) return fallback("timeout");
      if (!interior) return fallback("intermediate");
      if (!(d20 >= 0.10 - eps)) return fallback("d20");

      auto result = primary;
      result.gpm = std::round(sign * 60 * target / span * 1e4) / 1e4;
      result.span_s = span;
      if (primary.evidence != Evidence::PhaseUnknown) {
        const auto since = history.phase_since_ms();
        const bool crosses = since > last.at_ms || span > (last.at_ms - since) / 1000.0 + eps;
        result.evidence = crosses ? Evidence::CrossesTransition : Evidence::CurrentPhase;
      }
      if (span > 40) {
        const double expected = 20 * target / span;
        const double slow = 0.60 * expected + eps, fast = 1.40 * expected - eps;
        if ((d20 <= slow && d40 - d20 <= slow) || (d20 >= fast && d40 - d20 >= fast))
          return {result, primary, false, "veto"};
      }
      return {result, result, true, "selected"};
    }
    // A bracket can straddle the time limit. Check it before stopping.
    if (older >= max_s) return fallback("timeout");
    if (d >= 0.10 * target - eps && d <= 0.90 * target + eps) interior = true;
    age = older;
    distance = d;
  }
  return fallback("no_crossing");
}

}  // namespace comparison
