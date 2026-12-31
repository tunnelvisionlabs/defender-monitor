#include "distance_rate.h"
#include "ld8001h_reader.h"
#include "radar_reporting.h"
#include "rate_forecast.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace water_monitor;
using namespace comparison;

constexpr double two_pi = 6.283185307179586;
constexpr double scale = 2.54;  // US gal/in
static bool trace = false;

struct Scenario {
  const char *name;
  RatePhase phase;
  double before, after;  // US gal/min
  double change_s = 0, period_s = 0;
};

static void write_header() {
  std::printf("case,period_s,change_s,t,first_report_s,reported,volume_gal,clean_gal,"
              "age_s,reason");
  for (const auto *key : {"reference", "primary", "distance", "hybrid"}) {
    for (const auto *field : {"gpm", "method", "span_s", "evidence", "demand",
                              "status", "min", "no_refill_status", "no_refill_min"})
      std::printf(",%s_%s", key, field);
  }
  std::puts("");
}

static void write_values(const RateResult &r, const char *method, const Projection &p) {
  std::printf(",%.6f,%s,%.5f,%s,%.6f,%s,%.8f,%s,%.8f", r.gpm, method, r.span_s,
              rate_evidence_name(r.evidence), p.demand.gpm, p.primary.status,
              p.primary.minutes, p.no_refill.status, p.no_refill.minutes);
}

struct Replay {
  Scenario scenario;
  TankRate estimator;
  double first_report = NAN;

  // Score against the known clean movement. Never pass that reference or
  // the no-change control to the estimator or to either alternative.
  void tick(int t, uint64_t now, const TankLevel &level, double clean_gal, bool affected) {
    const auto &s = scenario;
    if (affected && !std::isfinite(first_report)) first_report = t;
    const auto primary = estimator.update(now, s.phase, 1, s.phase == RatePhase::Off, level);
    const auto c = compare_distance(estimator, primary, level.gallons_per_mm * 25.4);
    const auto q = t < s.change_s ? s.before : s.after;
    RateResult reference{q, 0, 0, RateMethod::None, RateEvidence::CurrentPhase};
    if (s.phase == RatePhase::Off && q == 0)
      reference = {0, NAN, NAN, RateMethod::QuietIdle, RateEvidence::QuietIdle};
    const auto truth = project(reference, s.phase, clean_gal);
    const auto actual = project(primary, s.phase, level.available_gallons);
    const auto distance = project(c.distance, s.phase, level.available_gallons);
    const auto hybrid = project(c.hybrid, s.phase, level.available_gallons);

    if (trace) {
      std::printf("%s,%.1f,%.1f,%d,%.1f,%d,%.8f,%.8f,%.3f,%s", s.name, s.period_s,
                  s.change_s, t, first_report, int(level.observed_at_ms == now),
                  level.available_gallons, clean_gal, primary.age_s, c.reason);
      write_values(reference, "clean", truth);
      write_values(primary, rate_method_name(primary.method), actual);
      write_values(c.distance, c.distance.measured() ? "distance" : "no_estimate", distance);
      write_values(c.hybrid, c.selected ? "distance" : rate_method_name(primary.method), hybrid);
      std::puts("");
    }

    if (std::strcmp(s.name, "slowdown") == 0) {
      if (t == 95) {
        assert(primary.gpm == 1.2 && c.selected && std::fabs(c.distance.gpm - 3.3802) < 0.001);
        assert(hybrid.primary.minutes < 22 && actual.primary.minutes > 61);
      }
      if (t == 100) {
        assert(std::fabs(c.distance.gpm - 3.2087) < 0.001 && !std::strcmp(c.reason, "veto"));
        assert(!c.selected && c.hybrid.gpm == 1.2 && std::fabs(hybrid.primary.minutes - 61.5) < 0.001);
      }
    }
    if (t >= 100 && t <= 180 && t % 5 == 0 && primary.measured() && c.hybrid.measured()) {
      ++count;
      primary_error += std::fabs(primary.gpm - q);
      hybrid_error += std::fabs(c.hybrid.gpm - q);
    }
  }

  unsigned count = 0;
  double primary_error = 0, hybrid_error = 0;
};

// Exact unrounded levels every five seconds. Amplitude is in gallons and
// the constructed error repeats every 4.1 gallons of clean travel.
static void ideal(Scenario s, double amplitude = 0) {
  Replay replay{s};
  TankLevel level;
  level.gallons_per_mm = scale / 25.4;
  for (int t = 0; t <= 180; ++t) {
    const double travel = (s.before * std::min<double>(t, s.change_s) +
                           s.after * std::max(0.0, t - s.change_s)) / 60;
    if (t % 5 == 0) {
      level.available_gallons = 80 - travel + amplitude * std::sin(two_pi * travel / 4.1);
      level.observed_at_ms = 1000 * t;
    }
    replay.tick(t, 1000 * t, level, 80 - travel, t % 5 == 0 && t > s.change_s);
  }
  if (s.change_s != 0) return;
  assert(replay.count == 17);
  if (amplitude) assert(replay.hybrid_error < 0.30 * replay.primary_error);
  else assert(replay.primary_error < 0.001 && replay.hybrid_error < 0.001);
  if (!trace) std::printf("%s: 17 samples, absolute error sums %.4f and %.4f\n",
                          s.name, replay.primary_error, replay.hybrid_error);
}

// Pressurized radar reports at 0, 3, 6, ... seconds. The first frame at
// -0.1 s establishes coverage. Each following block contains 30 frames.
static void radar(Scenario s) {
  Replay replay{s};
  TankVolume tank;
  TemplateNumberFake empty(1600), per_inch(scale);
  tank.restore(empty, per_inch);
  auto &gate = radar_report_gate();
  gate = {};
  bench::Ld8001hReader reader([](const bench::RadarObservation &obs, uint32_t now, bool gap) {
    radar_report_gate().sample(obs.filtered_metres, now, gap);
  });
  RadarReportGate control;
  for (int i = -1; i <= 1500; ++i) {
    const double t = i / 10.0;
    const uint32_t now = (i + 1) * 100;
    const double ripple = s.period_s ? 4 * std::sin(two_pi * t / s.period_s) : 0;
    const double original = 800 + s.before * t / 6;
    const double clean = original + (s.after - s.before) * std::max(0.0, t - s.change_s) / 6;
    const int mm = static_cast<int>(std::lround(clean + ripple));
    char frame[40];
    std::snprintf(frame, sizeof frame, "R=0.800 F=%d.%03d\n", mm / 1000, mm % 1000);
    for (const char *p = frame; *p; ++p) reader.feed(*p, now);
    control.sample(std::lround(original + ripple) / 1000.0f, now, i == -1);
    if (i % 10) continue;

    bench::RadarObservation obs;
    assert(reader.take_observation(now, obs) && obs.protocol == bench::RadarProtocol::Ascii);
    const auto report = gate.report(30, now);
    const auto unchanged = control.report(30, now);
    assert(bool(report) == (i % 30 == 0) && bool(report) == bool(unchanged));
    if (report) tank.observe_mm(gate.reported_mm(), now, gate.starts_series());
    // Compare to an identical ripple with no step. Neither the old slope
    // nor a normal ripple-induced change should start this second clock.
    const bool affected = report && t > s.change_s &&
        (s.before == s.after || std::fabs(*report - *unchanged) > 1e-6);
    replay.tick(i / 10, now, tank.level(), (1600 - clean) / 10, affected);
  }
  assert(replay.first_report > s.change_s && replay.first_report <= s.change_s + 6);
}

int main(int argc, char **argv) {
  trace = argc == 2 && std::strcmp(argv[1], "--trace") == 0;
  if (argc != 1 && !trace) return 2;
  if (trace) write_header();
  ideal({"draw", RatePhase::Off, 5, 5});
  ideal({"slow_draw", RatePhase::Off, 0.1, 0.1});
  ideal({"periodic_draw", RatePhase::Off, 5, 5}, 0.57);
  ideal({"fill", RatePhase::Running, -3.2, -3.2});
  ideal({"periodic_fill", RatePhase::Running, -3.2, -3.2}, 0.34);
  ideal({"slowdown", RatePhase::Running, 5.4, 1.2, 60});
  ideal({"idle_stop", RatePhase::Off, 5, 0, 60});
  for (double period : {0.0, 1.7, 2.0, 2.6, 3.9, 5.2, 6.6, 8.0}) {
    radar({"refill", RatePhase::Running, -3, -3, 0, period});
    for (int i = 0; i < 30; ++i) {
      const double change = 30 + i / 10.0;
      radar({"slower_fill", RatePhase::Running, -9, -3, change, period});
      radar({"reversal", RatePhase::Running, -3, 15, change, period});
      radar({"balance", RatePhase::Running, 12, 0, change, period});
    }
  }
  return std::ferror(stdout) ? 1 : 0;
}
