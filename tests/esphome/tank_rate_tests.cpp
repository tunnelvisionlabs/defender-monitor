#include "rate_monitor.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>

using water_monitor::RateResult;
using water_monitor::TankLevel;
using water_monitor::TankRate;
using Phase = water_monitor::RatePhase;
using Method = water_monitor::RateMethod;
using Evidence = water_monitor::RateEvidence;

// Put the first change after the idle warmup, near the 32-bit clock wrap.
static uint64_t at(int seconds) { return UINT32_MAX - 70000LL + seconds * 1000LL; }

struct Stream {
  TankRate rate;
  TankLevel level;
  Phase phase;
  uint32_t attempt;
  bool quiet;

  explicit Stream(Phase initial = Phase::Off)
      : phase(initial), attempt(initial == Phase::Off ? 0 : 1), quiet(initial == Phase::Off) {
    level.series = 1;
  }

  RateResult tick(int t) { return rate.update(at(t), phase, attempt, quiet, level); }

  RateResult observe(int t, double gallons) {
    level.available_gallons = gallons;
    level.observed_at_ms = at(t);
    return tick(t);
  }

  void warmup() {
    for (int t = -480; t < 0; ++t) observe(t, 80.2);
  }
};

static void fit(RateResult r, Method method, double gpm, double span, double age = 0,
                Evidence evidence = Evidence::CurrentPhase) {
  assert(r.method == method && r.evidence == evidence);
  assert(std::fabs(r.gpm - gpm) < 0.001 && r.span_s == span && r.age_s == age);
}

static void no_fit(RateResult r, Evidence evidence = Evidence::Collecting) {
  assert(r.evidence == evidence && std::isnan(r.span_s) && std::isnan(r.age_s));
  if (evidence == Evidence::QuietIdle) assert(r.method == Method::QuietIdle && r.gpm == 0);
  else assert(r.method == Method::None && std::isnan(r.gpm));
}

static void a_stopped_draw_expires_without_reusing_its_history() {
  Stream s;
  s.warmup();
  for (int t = 0; t <= 90; ++t) {
    const auto r = t % 10 ? s.tick(t) : s.observe(t, 80 - std::min(t, 60) * 0.015);
    if (t < 20) no_fit(r);
    if (t == 20) fit(r, Method::Recent, 0.90, 20);
    if (t >= 60) fit(r, Method::Steady, 0.90, 60, t - 60);
  }
  no_fit(s.tick(91), Evidence::QuietIdle);
  no_fit(s.observe(92, 79));
  no_fit(s.tick(212));
  no_fit(s.tick(213), Evidence::QuietIdle);
  s.quiet = false;
  no_fit(s.tick(214));
}

static void sparse_draw_keeps_its_age_and_span_across_pressure_changes() {
  Stream s;
  s.warmup();
  no_fit(s.observe(0, 80));
  no_fit(s.observe(67, 80 - 67.0 / 600));
  fit(s.observe(134, 80 - 134.0 / 600), Method::Extended, 0.1, 134);
  s.phase = Phase::Starting;
  s.quiet = false;
  ++s.attempt;
  fit(s.tick(140), Method::Extended, 0.1, 134, 6, Evidence::CrossesTransition);
  s.phase = Phase::Unknown;
  fit(s.tick(160), Method::Extended, 0.1, 134, 26, Evidence::PhaseUnknown);
  s.phase = Phase::Running;
  fit(s.tick(254), Method::Extended, 0.1, 134, 120, Evidence::CrossesTransition);
  no_fit(s.tick(255));
}

static void measured_balance_has_an_interval_and_quiet_idle_does_not() {
  Stream s;
  s.observe(0, 80);
  s.observe(30, 79.985);
  fit(s.observe(60, 79.97), Method::Extended, 0, 60);
  fit(s.tick(180), Method::Extended, 0, 60, 120);
  no_fit(s.tick(181), Evidence::QuietIdle);
}

static void recent_requires_real_movement_and_a_supported_middle_point() {
  for (double middle : {80.0, 79.920001, 79.92, 79.85, 79.70}) {
    Stream s;
    s.warmup();
    s.observe(0, 80);
    s.observe(10, middle);
    const auto r = s.observe(20, 79.70);
    if (middle == 79.92 || middle == 79.85) fit(r, Method::Recent, 0.90, 20);
    else no_fit(r);
  }
  for (double scale : {0.5, 1.0, 2.0}) {
    Stream s;
    s.observe(0, 80);
    s.observe(15, 80 - 0.15 * scale);
    const auto r = s.observe(20, 80 - 0.30 * scale);
    if (scale < 1) no_fit(r);
    else fit(r, Method::Recent, 0.90 * scale, 20);
  }
  // Exactly 10% inside the endpoints must survive binary rounding.
  Stream edge;
  edge.observe(0, 80);
  edge.observe(10, 79.89);
  fit(edge.observe(20, 78.90), Method::Recent, 3.3, 20);
}

static void thinning_preserves_a_boundary_until_the_new_interval_supports_a_rate() {
  Stream s;
  s.observe(0, 80);
  s.phase = Phase::Starting;
  ++s.attempt;
  s.quiet = false;
  s.observe(4, 79.9);
  // The 4 s pair straddles startup. It survives thinning but cannot vote
  // on the median. The other two slopes are 0.90 and 0.75.
  fit(s.observe(20, 79.7), Method::Recent, 0.825, 20, 0, Evidence::CrossesTransition);
  fit(s.observe(25, 79.6), Method::Recent, 0.8571, 21);
  s.phase = Phase::Engaged;
  s.observe(30, 79.5);
  s.phase = Phase::Running;
  s.observe(40, 79.35);
  fit(s.observe(50, 79.2), Method::Recent, 0.90, 20);
  ++s.attempt;
  fit(s.tick(51), Method::Recent, 0.90, 20, 1, Evidence::CrossesTransition);

  Stream same_phase;
  same_phase.observe(0, 80);
  same_phase.observe(4, 79.9);
  no_fit(same_phase.observe(20, 79.7));
}

static void a_reversal_or_slowdown_replaces_the_old_steady_rate() {
  for (auto stop : {Phase::Shutdown, Phase::Failed, Phase::Off}) {
    Stream s(Phase::Running);
    for (int t = 0; t < 100; t += 5) s.observe(t, 80 - t / 20.0);
    fit(s.observe(100, 75), Method::Steady, 3, 90);
    assert(s.observe(105, 75.125).gpm > 0);
    for (int t = 110; t <= 120; t += 5) s.observe(t, 75 + (t - 100) / 40.0);
    fit(s.observe(125, 75.625), Method::Recent, -1.5, 25);
    s.phase = stop;
    no_fit(s.tick(126));
    no_fit(s.observe(127, 75.65));
  }
  Stream slower(Phase::Running);
  for (int t = 0; t <= 100; t += 5) slower.observe(t, 80 - t / 20.0);
  for (int t = 105; t < 145; t += 5) slower.observe(t, 75 - (t - 100) / 120.0);
  fit(slower.observe(145, 74.625), Method::Recent, 0.5, 45);
}

static void a_delayed_off_correction_cannot_renew_a_draw_but_survives_expiry() {
  Stream s;
  s.observe(0, 80);
  s.observe(10, 79.85);
  s.observe(20, 79.70);
  fit(s.observe(30, 79.71), Method::Recent, 0.90, 20, 10);
  no_fit(s.tick(51));
  s.observe(60, 79.56);
  fit(s.observe(70, 79.41), Method::Recent, 0.45, 40);
  fit(s.tick(114), Method::Recent, 0.45, 40, 44);
  no_fit(s.tick(115), Evidence::QuietIdle);
}

static void a_future_or_duplicate_timestamp_cannot_add_a_slope_point() {
  Stream s;
  s.observe(0, 80);
  s.observe(10, 79.85);
  s.level.observed_at_ms = at(20);
  s.level.available_gallons = 79.70;
  assert(s.tick(19).method == Method::None);

  Stream duplicate;
  duplicate.observe(0, 80);
  duplicate.observe(0, 79.85);
  no_fit(duplicate.observe(20, 79.70));
}

static void series_geometry_and_time_discontinuities_discard_the_fit() {
  enum Event { Loss, NewSeries, Recalibration, Backward, Gap };
  for (auto event : {Loss, NewSeries, Recalibration, Backward, Gap}) {
    Stream s(Phase::Running);
    s.observe(0, 80);
    s.observe(10, 79.85);
    fit(s.observe(20, 79.70), Method::Recent, 0.90, 20);
    if (event == Loss) {
      s.level = {};
      no_fit(s.tick(21), Evidence::SourceUnavailable);
      ++s.level.series;
    }
    if (event == NewSeries) ++s.level.series;
    if (event == Recalibration) {
      ++s.level.revision;
      s.level.available_gallons = 100;
      no_fit(s.tick(21));  // Recalculation at the original observation time.
      no_fit(s.tick(22));
      assert(s.rate.size() == 0);
    }
    const int next = event == Backward ? 19 : event == Gap ? 171 : 25;
    no_fit(s.observe(next, 79.55));
  }
}

static void sparse_history_uses_observation_time_and_bounded_retention() {
  for (int gap : {150, 151}) {
    Stream s;
    s.observe(0, 80);
    s.observe(gap, 79.75);
    const auto r = s.observe(gap + 150, 79.5);
    if (gap == 150) fit(r, Method::Extended, 0.10, 300);
    else no_fit(r);
  }
  for (int change : {360, 361}) {
    Stream s;
    for (int t = 0; t <= 300; t += 60) s.observe(t, 80);
    s.observe(change, 80 - change / 600.0);
    const auto r = s.observe(450, 79.25);
    if (change == 360) fit(r, Method::Extended, 0.10, 450);
    else no_fit(r);
  }
  Stream slow(Phase::Running);
  for (int t = 0; t < 750; t += 5) slow.observe(t, 80 - t / 1000.0);
  fit(slow.observe(750, 79.25), Method::Extended, 0.06, 300);
  // 61 points on the closed five-minute interval plus three older anchors.
  assert(slow.rate.size() == 64 && slow.rate.points()[0].at_ms == at(435));
  for (int t = 900; t <= 1650; t += 150) slow.tick(t);
  assert(slow.rate.size() == 1 && slow.rate.points()[0].at_ms == at(750));
  slow.tick(1651);
  assert(slow.rate.size() == 0);
}

static void the_loop_applies_simultaneous_events_once_and_preserves_real_times() {
  water_monitor::RateMonitor monitor;
  TankLevel level;
  auto submit = [&](uint64_t now, double gallons, Phase phase, uint64_t pressure_time) {
    level.available_gallons = gallons;
    level.observed_at_ms = now;
    assert(monitor.poll(now + 8, level, phase, 1, pressure_time, false));
    assert(!monitor.poll(now + 9, level, phase, 1, pressure_time, false));
  };
  submit(0, 80, Phase::Starting, 0);
  submit(10000, 79.85, Phase::Engaged, 10000);
  submit(20000, 79.70, Phase::Running, 19995);
  fit(monitor.result(), Method::Recent, 0.9, 20, 0.008, Evidence::CrossesTransition);
  submit(30000, 79.55, Phase::Running, 29995);
  fit(monitor.result(), Method::Recent, 0.9, 20, 0.008);

  struct Number {
    float state = NAN;
    bool has_state() const { return std::isfinite(state); }
    void publish_state(float x) { state = x; }
  } rate, window, age;
  struct Text {
    std::string state;
    bool has_state() const { return !state.empty(); }
    void publish_state(const char *s) { state = s; }
  } method, evidence;
  monitor.publish(rate, window, age, method, evidence);
  assert(method.state == "recent" && evidence.state == "current_phase");
  assert(rate.state == 0.9f && window.state == 20 && age.state == 0.008f);
  assert(monitor.poll(31000, {}, Phase::Unknown, 1, 31000, false));
  monitor.publish(rate, window, age, method, evidence);
  assert(method.state == "no_estimate" && evidence.state == "source_unavailable");
  assert(std::isnan(rate.state) && std::isnan(window.state) && std::isnan(age.state));
}

int main() {
  the_loop_applies_simultaneous_events_once_and_preserves_real_times();
  a_stopped_draw_expires_without_reusing_its_history();
  sparse_draw_keeps_its_age_and_span_across_pressure_changes();
  measured_balance_has_an_interval_and_quiet_idle_does_not();
  recent_requires_real_movement_and_a_supported_middle_point();
  thinning_preserves_a_boundary_until_the_new_interval_supports_a_rate();
  a_reversal_or_slowdown_replaces_the_old_steady_rate();
  a_delayed_off_correction_cannot_renew_a_draw_but_survives_expiry();
  a_future_or_duplicate_timestamp_cannot_add_a_slope_point();
  series_geometry_and_time_discontinuities_discard_the_fit();
  sparse_history_uses_observation_time_and_bounded_retention();
  std::puts("Tank net discharge scenarios passed");
}
