#include "pressure_diagnostics.h"
#include "water_demand.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <optional>

using namespace water_monitor;

struct Cycle {
  PressureLoop pressure;
  PressureDiagnostics diagnostics;
  WaterDemand monitor;
  TankLevel level;
  uint64_t now = 0;

  Cycle() {
    diagnostics.begin(1, now);
    advance(3000, 0);
    assert(phase() == RatePhase::Off);
  }

  // Pressure is sampled every 50 ms. Only the last conversion coincides
  // with the supplied tank report. NaN represents loss of filtered support.
  void advance(uint32_t ms, float psi, std::optional<double> gallons = {}) {
    for (; ms; ms -= 50) {
      now += 50;
      auto reading = pressure.update(0.48f + 0.0192f * psi, static_cast<uint32_t>(now));
      diagnostics.update(pressure, reading, now);
      if (ms == 50 && gallons) {
        if (!std::isfinite(*gallons)) {
          level.observed_at_ms.reset();
        } else {
          if (!level.observed_at_ms) ++level.series;
          level.observed_at_ms = now;
        }
        level.available_gallons = *gallons;
      }
      monitor.poll(now, level, phase(), diagnostics.attempt(), diagnostics.last_sample_ms(),
                   RefillProgress::Clear);
    }
  }

  RatePhase phase() const { return diagnostics.rate_phase(now); }
  const RateResult &rate() const { return monitor.rates().result(); }
  const DemandResult &demand() const { return monitor.result(); }
  void withheld() const {
    const auto &d = demand();
    assert(std::isnan(d.gpm) && !d.production_assumed.has_value());
  }

  void draw() {
    // Four gal/min while off, reaching 60 gal five seconds after this fit.
    for (int t = 0; t <= 60; t += 10) advance(t ? 10000 : 1000, 0, 60 + (65 - t) / 15.0);
    assert(rate().method == RateMethod::Steady && rate().gpm == 4);
    assert(demand().gpm == 4 && demand().production_assumed == false);
  }

  void engage(double gallons) {
    advance(50, 38);
    assert(phase() == RatePhase::Starting);
    withheld();
    advance(3950, 38);
    advance(50, 28, gallons);
    assert(phase() == RatePhase::Engaged);
    withheld();
  }
};

static void a_steady_draw_needs_a_new_fit_from_engagement_before_adding_production() {
  Cycle s;
  s.draw();
  s.advance(950, 0);
  s.engage(60);
  s.advance(5000, 40);
  assert(s.phase() == RatePhase::Running && s.rate().gpm == 4);
  assert(s.rate().evidence == RateEvidence::CrossesTransition && s.rate().age_s == 5);
  s.withheld();  // Crediting this old draw with production would report 7.
  s.advance(5000, 40, 59.833333);
  s.withheld();
  s.advance(10000, 40, 59.666667);
  assert(s.rate().evidence == RateEvidence::CurrentPhase && s.rate().span_s == 20);
  assert(s.rate().gpm == 1 && s.demand().gpm == 4 && s.demand().production_assumed == true);
}

static void a_measured_draw_during_flush_cannot_establish_demand_after_low_return() {
  Cycle s;
  s.engage(80);
  s.advance(10000, 40, 79.5);
  s.advance(10000, 40, 79);
  assert(s.rate().gpm == 3 && s.demand().gpm == 6);
  s.advance(950, 40);
  s.advance(50, 60, 78.95);
  assert(s.phase() == RatePhase::Shutdown);
  s.withheld();
  s.advance(9950, 25);
  s.advance(50, 38, 78.45);
  s.advance(10000, 53, 77.95);
  assert(s.phase() == RatePhase::Shutdown && s.rate().evidence == RateEvidence::CurrentPhase);
  assert(s.rate().gpm == 3);
  s.withheld();
  s.advance(950, 53);
  s.advance(50, 15);
  assert(s.phase() == RatePhase::Off && s.rate().evidence == RateEvidence::CrossesTransition);
  assert(s.rate().gpm == 3 && s.rate().age_s == 1);
  s.withheld();
  s.advance(1000, 7, 77.85);
  s.advance(10000, 7, 77.35);
  s.withheld();
  s.advance(10000, 7, 76.85);
  assert(s.demand().gpm == 3 && s.demand().production_assumed == false);
}

static void a_failed_attempt_cannot_supply_the_retry_with_production_evidence() {
  Cycle s;
  s.draw();
  s.advance(950, 0);
  s.engage(60);
  s.advance(2950, 35);
  s.advance(100, 51);
  assert(s.phase() == RatePhase::Failed);
  s.withheld();
  s.advance(9950, 7);
  assert(s.phase() == RatePhase::Off && s.rate().age_s == 13);
  s.withheld();
  s.engage(59);
  assert(s.diagnostics.attempt() == 2);
  s.advance(10000, 40, 58.833333);
  assert(s.phase() == RatePhase::Running && s.rate().evidence == RateEvidence::CrossesTransition);
  s.withheld();
  s.advance(10000, 40, 58.666667);
  assert(s.rate().span_s == 20 && s.demand().gpm == 4 && s.demand().production_assumed == true);
}

static void lost_pressure_preserves_a_draw_but_lost_level_requires_a_new_baseline() {
  Cycle s;
  s.draw();
  s.advance(1000, NAN);
  assert(s.rate().evidence == RateEvidence::PhaseUnknown && s.rate().age_s == 1);
  s.withheld();
  s.advance(2050, 0);
  assert(s.phase() == RatePhase::Off && s.rate().evidence == RateEvidence::CrossesTransition);
  assert(s.rate().gpm == 4 && s.rate().age_s == 3.05);
  s.withheld();
  s.advance(950, 0, NAN);
  assert(s.rate().evidence == RateEvidence::SourceUnavailable && std::isnan(s.rate().age_s));
  s.withheld();
  s.advance(1000, 0, 60);
  s.advance(10000, 0, 59.5);
  assert(!s.rate().measured());
  s.withheld();
  s.advance(10000, 0, 59);
  assert(s.rate().age_s == 0 && s.rate().span_s == 20);
  assert(s.demand().gpm == 3 && s.demand().production_assumed == false);
  s.monitor.poll(s.now, s.level, s.phase(), s.diagnostics.attempt(), s.diagnostics.last_sample_ms(),
                 RefillProgress::Unverified);
  s.withheld();
}

int main() {
  a_steady_draw_needs_a_new_fit_from_engagement_before_adding_production();
  a_measured_draw_during_flush_cannot_establish_demand_after_low_return();
  a_failed_attempt_cannot_supply_the_retry_with_production_evidence();
  lost_pressure_preserves_a_draw_but_lost_level_requires_a_new_baseline();
  std::puts("Demand across pressure phases passed");
}
