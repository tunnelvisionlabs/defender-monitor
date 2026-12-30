#include "ld8001h_reader.h"
#include "radar_reporting.h"
#include "tank_rate.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace water_monitor;

struct Stream {
  bench::Ld8001hReader reader{[](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    radar_report_gate().sample(frame.filtered_metres, at, gap);
  }};
  TankVolume tank;
  TankRate rate;
  TemplateNumberFake scale{2.54f};  // 0.10 US gal/mm
  uint32_t now = 0;

  Stream() {
    radar_report_gate() = {};
    TemplateNumberFake empty{1600};
    tank.restore(empty, scale);
  }

  // Ten filtered frames per check. Raw stays plausible even during loss.
  RateResult second(int mm, int last = -1, bool running = false) {
    for (int i = 0; i < 10; ++i) {
      now += 100;
      char line[40];
      std::snprintf(line, sizeof line, "R=0.790 F=0.%03d\n", i == 9 && last >= 0 ? last : mm);
      for (const char *p = line; *p; ++p) reader.feed(*p, now);
    }
    bench::RadarObservation obs;
    assert(reader.take_observation(now, obs));
    auto &gate = radar_report_gate();
    if (gate.report(running ? 30 : 2, now)) tank.observe_mm(gate.reported_mm(), now, gate.starts_series());
    return rate.update(now, running ? RatePhase::Running : RatePhase::Off, running,
                       !running, tank.level());
  }

  void draw() {
    for (int s = 0; s <= 30; ++s) {
      // A single invalid frame at the 20 s check leaves nine new valid
      // readings. Losing continuity here would suppress the first fit.
      auto r = second(800 + 2 * (s / 10), s == 20 ? 0 : -1);
      if (s == 20 || s == 30) {
        assert(r.method == RateMethod::Recent && std::fabs(r.gpm - 1.2) < 0.001);
        assert(r.span_s == s && r.age_s == 0);
      }
    }
  }
};

static void declared_loss_requires_a_new_baseline_even_at_the_same_distance() {
  for (int duration : {16, 18, 33}) {
    Stream stream;
    stream.draw();
    const auto before = stream.tank.level().available_gallons;
    // Support drops on the second invalid check and returns on the second
    // healthy one. The unavailable interval therefore lasts exactly duration.
    auto r = stream.second(0);
    assert(r.age_s == 1 && std::fabs(r.gpm - 1.2) < 0.001);
    for (int i = 2; i <= duration + 1; ++i) {
      r = stream.second(i > duration ? 806 : 0, i == 8 ? 900 : -1);
      assert(r.evidence == RateEvidence::SourceUnavailable && std::isnan(r.gpm));
      assert(std::isnan(r.age_s) && std::isnan(r.span_s));
    }
    r = stream.second(806);
    assert(stream.tank.level().available_gallons == before && !stream.tank.level().moved_at_ms);
    assert(r.evidence == RateEvidence::Collecting && std::isnan(r.gpm));
    for (int s = 1; s <= 20; ++s) {
      r = stream.second(806 + 2 * (s / 10));
      if (s < 20) assert(std::isnan(r.gpm));
    }
    assert(r.span_s == 20 && std::fabs(r.gpm - 1.2) < 0.001);
  }
}

static void geometry_restarts_the_fit_but_pressure_only_changes_evidence() {
  Stream stream;
  stream.draw();
  auto &tank = stream.tank;
  stream.scale.request(5.08f, [&](float value) {
    assert(tank.edit(stream.scale, TankVolume::Setting::GallonsPerInch, value));
  });
  auto r = stream.rate.update(stream.now + 100, RatePhase::Off, 0, true, tank.level());
  assert(std::isnan(r.gpm) && r.evidence == RateEvidence::Collecting);
  for (int s = 1; s <= 30; ++s) r = stream.second(806 + 2 * (s / 10));
  assert(std::fabs(r.gpm - 2.4) < 0.001 && r.evidence == RateEvidence::CurrentPhase);
  const auto span = r.span_s;
  r = stream.rate.update(stream.now + 1000, RatePhase::Unknown, 0, false, tank.level());
  assert(r.evidence == RateEvidence::PhaseUnknown && r.age_s == 1 && r.span_s == span);
  r = stream.rate.update(stream.now + 2000, RatePhase::Starting, 1, false, tank.level());
  assert(r.evidence == RateEvidence::CrossesTransition && r.age_s == 2 && r.span_s == span);
  assert(std::fabs(r.gpm - 2.4) < 0.001);
}

static void pressurized_ripple_uses_fractional_reports_only_when_published() {
  Stream stream;
  auto r = stream.second(850, 850, true);
  // A 1 mm refill every three seconds. The block loses the two extremes
  // and keeps +1/28 mm, then the previous block contributes another 1/3 mm.
  constexpr int ripple[] = {-10, 1, 10};
  for (int s = 1; s <= 120; ++s) {
    const int base = 850 - (s + 2) / 3;
    r = stream.second(base, base + ripple[(s - 1) % 3], true);
  }
  assert(std::fabs(stream.tank.level().available_gallons - 78.963095) < 0.001);
  assert(std::fabs(r.gpm + 2) < 0.001 && r.age_s == 0);
  for (int age : {1, 2}) {
    const auto held = stream.second(809, 809, true);
    assert(held.gpm == r.gpm && held.age_s == age && held.span_s == r.span_s);
  }
}

// Isolate estimator response from radar quantization. Sample exact levels
// every five seconds and evaluate once per second. Score the 120 s starting
// at the change, including any live old rate and the quiet display zero.
static void measure(const char *name, RatePhase phase, double before, double target) {
  TankRate rate;
  TankLevel level;
  level.gallons_per_mm = 0.1;
  level.series = 1;
  const int change = before == 0 ? 0 : 100;
  int first = -1, settled = -1, count = 0;
  double mean = 0, sum_squares = 0;
  for (int t = 0; t < change + 120; ++t) {
    const uint64_t now = t * 1000;
    if (t % 5 == 0) {
      const double gallons = 80 - (before * std::min(t, change) +
                                   target * std::max(0, t - change)) / 60;
      if (t && gallons != level.available_gallons) level.moved_at_ms = now;
      level.available_gallons = level.relative_gallons = gallons;
      level.observed_at_ms = now;
    }
    const auto r = rate.update(now, phase, 1, phase == RatePhase::Off, level);
    if (t < change) continue;
    const double error = r.gpm - target;
    if (std::isfinite(error)) {
      const double delta = error - mean;
      mean += delta / ++count;
      sum_squares += delta * (error - mean);
    }
    if (std::fabs(error) <= std::max(0.10, 0.15 * std::fabs(target))) {
      if (first < 0) first = t;
      if (settled < 0 && t - first >= 15) settled = first - change;
    } else {
      first = -1;
    }
    if (t == change + 119) assert(std::fabs(error) < 0.001);
  }
  assert(settled >= 0);
  std::printf("%s  settled %d s  residual SD %.4f gal/min  %d finite ticks\n",
              name, settled, std::sqrt(sum_squares / count), count);
}

int main() {
  declared_loss_requires_a_new_baseline_even_at_the_same_distance();
  geometry_restarts_the_fit_but_pressure_only_changes_evidence();
  pressurized_ripple_uses_fractional_reports_only_when_published();
  measure("draw", RatePhase::Off, 0, 3);
  measure("slowdown", RatePhase::Off, 3, 0.9);
  measure("refill", RatePhase::Running, 0, -1.5);
  measure("stop", RatePhase::Off, 3, 0);
  measure("reversal", RatePhase::Running, 3, -1.5);
}
