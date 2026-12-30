#include "distance_rate.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

using comparison::Comparison;
using Evidence = water_monitor::RateEvidence;
using Phase = water_monitor::RatePhase;

struct Trace {
  water_monitor::TankRate history;
  water_monitor::TankLevel level;
  water_monitor::RateResult primary;

  void tick(int seconds, Phase phase = Phase::Off) {
    primary = history.update(seconds * 1000, phase, 1, false, level);
  }

  void observe(int seconds, double gallons, Phase phase = Phase::Off) {
    level.observed_at_ms = seconds * 1000;
    level.available_gallons = gallons;
    tick(seconds, phase);
  }

  void ramp(double gpm, int end = 120) {
    for (int t = 0; t <= end; t += 5)
      observe(t, 80 - gpm * t / 60, gpm > 0 ? Phase::Off : Phase::Running);
  }

  Comparison compare(double scale = 2.54, int mm = 41, int limit = 90) const {
    return comparison::compare_distance(history, primary, scale, mm, limit);
  }

  void rejected(const char *reason, double scale = 2.54, int mm = 41, int limit = 90) const {
    const auto c = compare(scale, mm, limit);
    assert(!c.selected && std::strcmp(c.reason, reason) == 0);
    assert(!c.distance.measured() && std::isnan(c.distance.gpm));
    assert(c.hybrid.method == primary.method && c.hybrid.evidence == primary.evidence);
    if (primary.measured()) {
      assert(c.hybrid.gpm == primary.gpm && c.hybrid.span_s == primary.span_s);
      assert(c.hybrid.age_s == primary.age_s);
    }
  }
};

static void chosen(const Comparison &c, double rate, double span) {
  assert(c.selected && std::strcmp(c.reason, "selected") == 0);
  assert(std::abs(c.distance.gpm - rate) < 0.001 && std::abs(c.distance.span_s - span) < 0.01);
  assert(c.hybrid.gpm == c.distance.gpm && c.hybrid.span_s == c.distance.span_s);
  assert(c.hybrid.age_s == c.distance.age_s && c.hybrid.evidence == c.distance.evidence);
}

static void calibrated_travel_uses_both_directions_and_inclusive_time_limits() {
  Trace draw, fill, slow, fast, lower, upper;
  draw.ramp(5);
  chosen(comparison::compare_distance(draw.history, draw.primary, 2.54), 5, 49.2);
  draw.rejected("timeout", 2.54, 41, 40);
  chosen(draw.compare(2.54, 32, 40), 5, 38.4);
  // A bracket can end beyond the limit while the crossing is still in time.
  Trace irregular;
  irregular.ramp(5, 50);
  irregular.observe(57, 75.25);
  chosen(irregular.compare(2.54, 41, 50), 5, 49.2);
  chosen(draw.compare(1.27), 5, 24.6);
  for (double invalid : {0.0, -1.0, 100.01, std::nan("")}) draw.rejected("geometry", invalid);
  fill.ramp(-3);
  chosen(fill.compare(), -3, 82);
  slow.ramp(2);
  slow.rejected("timeout");
  fast.ramp(15);
  fast.rejected("short");
  lower.ramp(12.3);
  chosen(lower.compare(), 12.3, 20);
  upper.ramp(4.1 / 1.5);
  chosen(upper.compare(), 4.1 / 1.5, 90);
}

static void a_gap_or_excessive_retreat_stops_the_backward_walk() {
  for (int gap : {20, 21}) {
    Trace s;
    s.ramp(5, 60);
    for (int t = 60 + gap; t <= 80 + gap; t += 5) s.observe(t, 80 - 5.0 * t / 60);
    if (gap == 20) chosen(s.compare(), 5, 49.2);
    else s.rejected("gap");
  }
  for (double retreat : {0.33, 0.3301}) {
    Trace s;
    for (int t = 0; t <= 100; t += 5)
      s.observe(t, t == 75 ? 80 - 5.0 * 70 / 60 + retreat : 80 - 5.0 * t / 60);
    if (retreat == 0.33) chosen(s.compare(), 5, 49.2);
    else s.rejected("retreat");
  }
}

static void a_jump_needs_real_intermediate_travel_and_recent_support() {
  Trace jump;
  jump.observe(15, 80);
  // The new phase supports a small primary draw. Only the preceding jump
  // crosses 4.1 gallons and no observed point is inside that crossing.
  jump.observe(20, 75.9, Phase::Running);
  jump.observe(30, 75.75, Phase::Running);
  jump.observe(40, 75.60, Phase::Running);
  jump.rejected("intermediate");

  for (double tail : {0.099, 0.10}) {
    Trace s;
    for (int t = 0; t <= 60; t += 5)
      s.observe(t, 80 - 4.02 * std::min(t, 40) / 40 - tail * std::max(0, t - 40) / 20);
    if (tail < 0.10) s.rejected("d20");
    else assert(s.compare().selected);
  }
}

static void a_sustained_speedup_vetoes_but_keeps_the_crossing_for_comparison() {
  Trace s;
  for (int t = 0; t <= 60; t += 5)
    s.observe(t, 80 - 0.005 * std::min(t, 20) - 0.1 * std::max(0, t - 20));
  const auto c = s.compare();
  assert(!c.selected && std::strcmp(c.reason, "veto") == 0);
  assert(c.distance.gpm == 4.1 && c.distance.span_s == 60);
  assert(c.hybrid.gpm == s.primary.gpm && c.hybrid.span_s == s.primary.span_s);
}

static void pressure_ticks_reclassify_the_actual_span_without_moving_its_endpoint() {
  Trace s;
  for (int t = 0; t <= 120; t += 5)
    s.observe(t, 80 - 5.0 * t / 60, t < 90 ? Phase::Off : Phase::Running);
  assert(s.primary.evidence == Evidence::CurrentPhase);
  assert(s.compare().hybrid.evidence == Evidence::CrossesTransition);
  assert(s.compare(1.27).hybrid.evidence == Evidence::CurrentPhase);
  s.observe(125, 70, Phase::Running);
  chosen(s.compare(), 5, 49.2);
  assert(s.compare().distance.age_s == 5);
  s.tick(130, Phase::Unknown);
  assert(s.compare().hybrid.evidence == Evidence::PhaseUnknown);
  s.tick(150, Phase::Shutdown);
  chosen(s.compare(), 5, 49.2);
  assert(s.compare().hybrid.age_s == 30 && s.compare().hybrid.evidence == Evidence::CrossesTransition);
  s.tick(151, Phase::Shutdown);
  s.rejected("no_fit");

  Trace correction;
  correction.ramp(5);
  correction.observe(125, 70.05);  // Off-phase correction cannot renew the draw.
  correction.rejected("endpoint");
  Trace balance;
  balance.ramp(0.02);
  balance.rejected("zero");
}

int main() {
  calibrated_travel_uses_both_directions_and_inclusive_time_limits();
  a_gap_or_excessive_retreat_stops_the_backward_walk();
  a_jump_needs_real_intermediate_travel_and_recent_support();
  a_sustained_speedup_vetoes_but_keeps_the_crossing_for_comparison();
  pressure_ticks_reclassify_the_actual_span_without_moving_its_endpoint();
  std::puts("Offline travel-rate scenarios passed");
}
