#include "ld8001h_reader.h"
#include "loss_window.h"
#include "radar_reporting.h"
#include "tank_volume.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

struct Replay {
  bench::Ld8001hReader reader{[](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    water_monitor::radar_report_gate().sample(frame.filtered_metres, at, gap);
  }};
  bench::RadarObservation latest;
  water_monitor::TankVolume tank;

  explicit Replay(float reference = 1000, float gallons_per_inch = 2) {
    water_monitor::radar_report_gate() = {};
    TemplateNumberFake empty{reference}, scale{gallons_per_inch};
    tank.restore(empty, scale);
  }

  void feed(uint32_t now, int mm, int raw = 812) {
    char line[40];
    std::snprintf(line, sizeof line, "R=0.%03d F=%d.%03d\n", raw, mm / 1000, mm % 1000);
    for (const char *p = line; *p; ++p) reader.feed(*p, now);
  }

  std::optional<float> check(uint32_t now, float psi = 2) {
    assert(reader.take_observation(now, latest));
    auto &gate = water_monitor::radar_report_gate();
    const auto out = gate.report(psi, now);
    if (out) tank.observe_mm(gate.reported_mm(), now, gate.starts_series());
    return out;
  }
};

static void unconfigured_tank_keeps_the_original_radar_distance() {
  Replay r(0);
  r.feed(0, 980);
  r.feed(100, 980);
  assert(r.check(100).value() == 0.980f);
  const auto &s = r.tank.level();
  assert(std::isnan(s.relative_gallons) && std::isnan(s.available_gallons));
}

static void identical_recovery_after_loss_starts_a_new_baseline() {
  enum Loss { RawOnly, Silence, BetweenChecks };
  for (auto loss : {RawOnly, Silence, BetweenChecks}) {
    Replay r;
    const auto &s = r.tank.level();
    r.feed(0, 980);
    r.feed(100, 980);
    assert(r.check(100).value() == 0.980f && !s.moved_at_ms);
    r.feed(1000, 990);
    assert(r.check(1100).value() == 0.990f && s.moved_at_ms == 1100);
    const auto original_series = s.series;
    if (loss == RawOnly) {
      for (uint32_t t = 1200; t <= 2100; t += 100) r.feed(t, 0);
      assert(std::isnan(r.check(2100).value()));
      assert(r.latest.raw_metres == 0.812f && std::isnan(r.latest.filtered_metres));
    } else {
      assert(!r.check(2100) && !r.check(3100));
      if (loss == Silence) assert(std::isnan(r.check(4100).value()));
    }
    if (loss != BetweenChecks) {
      assert(std::isnan(s.relative_gallons) && std::isnan(s.available_gallons));
      assert(!s.moved_at_ms);
    }
    // In the third case two fresh frames arrive before the next check.
    // No unavailable publication separates the two identical distances.
    const uint32_t recovery = loss == RawOnly ? 3100 : loss == Silence ? 5100 : 4100;
    r.feed(recovery - 100, 990);
    r.feed(recovery, 990);
    assert(r.check(recovery).value() == 0.990f);
    assert(s.observed_at_ms == recovery && !s.moved_at_ms && s.series != original_series);
    assert(std::fabs(s.available_gallons - 20.0 / 25.4) < 0.001);
  }
}

static void an_unchanged_idle_refresh_keeps_the_last_movement_time() {
  Replay r;
  const auto &s = r.tank.level();
  r.feed(0, 980);
  r.feed(100, 980);
  r.check(100);
  for (uint32_t t = 1100; t <= 61100; t += 1000) {
    r.feed(t, 990, 0);  // Raw loss alone cannot invalidate a supported level.
    const auto out = r.check(t);
    assert(out.has_value() == (t == 1100 || t == 61100));
    assert(s.observed_at_ms == (t == 61100 ? 61100 : 1100) && s.moved_at_ms == 1100);
    assert(std::isfinite(s.available_gallons));
  }
}

static void whole_millimetres_land_exactly_on_full_start_and_empty() {
  Replay r(1505, 2.54f);  // 0.1 gal/mm
  const auto &s = r.tank.level();
  r.feed(0, 535);
  r.feed(100, 535);
  r.check(100);
  assert(s.available_gallons == 97);
  r.feed(1100, 1102);
  r.check(1100);
  assert(s.available_gallons == 40.3);
  r.feed(2100, 1505);
  r.check(2100);
  assert(s.relative_gallons == 0 && s.available_gallons == 0);
}

static void quiet_fractional_means_one_mm_apart_confirm_zero_but_a_wider_span_does_not() {
  for (bool wider : {false, true}) {
    Replay r(1385, 2.7888f);
    water_monitor::LossWindow loss;
    std::optional<water_monitor::LossCandidate> result;
    uint32_t now = 100;
    r.feed(0, 516);
    r.feed(now, 516);
    r.check(now);
    const auto &level = r.tank.level();
    auto second = [&](int mm, int raised_frames) {
      for (int i = 0; i < 10; ++i) {
        now += 100;
        r.feed(now, mm + (i < raised_frames));
      }
      const auto report = r.check(now);
      if (loss.size()) result = loss.observe(now, level.available_gallons, level.gallons_per_mm);
      return report;
    };

    for (int point = 0; point <= 24; ++point) {
      // A return to 516 mm lets each small refill qualify independently.
      // The final five seconds average 513.5 and 514.5 mm alternately.
      // One extra mm in just one of 50 frames makes the span 1.02 mm.
      if (point) for (int s = 0; s < 239; ++s) second(516, 0);
      const int mm = 513 + point % 2;
      const bool extra = wider && point % 2;
      for (int s = 0; s < 60; ++s) second(mm, 5);
      const auto report = second(mm, extra ? 6 : 5);
      const double mean = mm + (extra ? 0.52 : 0.5);
      assert(report && *report == static_cast<float>(mean / 1000));
      const double expected = (1385 - mean) * 2.7888 / 25.4;
      assert(std::abs(level.available_gallons - expected) < 1e-10);
      if (!point) loss.observe(now, level.available_gallons, level.gallons_per_mm);
      if (point < 24) assert(!result);
    }
    assert(loss.minutes() == 120);
    if (wider) assert(!result);
    else assert(result && result->gph == 0);
  }
}

static void trimmed_means_stay_on_the_correct_side_of_full_and_empty() {
  for (int mm : {535, 1505}) {
    for (int offset : {-1, 1}) {
      Replay r(1505, 2.54f);
      r.feed(0, mm);
      r.feed(100, mm);
      r.check(100, 30);
      // Trimming leaves one displaced frame out of 28. Snapping this
      // mean to a whole mm would hide a real difference at the threshold.
      for (int i = 1; i <= 30; ++i) {
        const uint32_t t = 100 + i * 100;
        r.feed(t, i <= 2 ? mm + offset : mm);
        if (i % 10 == 0) r.check(t, 30);
      }
      const auto &s = r.tank.level();
      const double expected = (mm == 535 ? 97 : 0) - offset / 280.0;
      assert(std::abs(s.relative_gallons - expected) < 1e-10);
      assert(s.available_gallons == (expected > 0 ? s.relative_gallons : 0));
    }
  }
}

static void pressurized_volume_uses_the_unrounded_two_block_report_once() {
  Replay r;
  const auto &s = r.tank.level();
  r.feed(0, 990);
  r.feed(100, 990);
  r.check(100, 30);
  for (int i = 0; i < 60; ++i) {
    const uint32_t t = 200 + i * 100;
    // After trimming, block one contains fourteen readings each at 987
    // and 988 mm. Block two contains only 980 mm. The blend is 982.5 mm.
    const int mm = i < 30 ? 987 + i % 2 : 980;
    r.feed(t, i % 30 == 0 ? 300 : i % 30 == 29 ? 1400 : mm);
    if (i % 10 != 9) continue;
    const auto out = r.check(t, 30);
    if (i % 30 != 29) {
      assert(!out && s.observed_at_ms == (i < 30 ? 100 : 3100));
      continue;
    }
    assert(out && std::fabs(*out - (i < 30 ? 0.9875f : 0.9825f)) < 0.000001f);
    const double gallons = (i < 30 ? 25.0 : 35.0) / 25.4;
    assert(std::fabs(s.available_gallons - gallons) < 0.001);
    assert(std::fabs(s.relative_gallons - gallons) < 0.001);
    assert(s.observed_at_ms == t && s.moved_at_ms == t);
  }
}

int main() {
  unconfigured_tank_keeps_the_original_radar_distance();
  identical_recovery_after_loss_starts_a_new_baseline();
  an_unchanged_idle_refresh_keeps_the_last_movement_time();
  whole_millimetres_land_exactly_on_full_start_and_empty();
  quiet_fractional_means_one_mm_apart_confirm_zero_but_a_wider_span_does_not();
  trimmed_means_stay_on_the_correct_side_of_full_and_empty();
  pressurized_volume_uses_the_unrounded_two_block_report_once();
  std::puts("Tank radar integration scenarios passed");
}
