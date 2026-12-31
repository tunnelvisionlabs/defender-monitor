#include "ld8001h_reader.h"
#include "pressure_loop.h"
#include "radar_reporting.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using water_monitor::RadarReportGate;

static std::optional<float> step(RadarReportGate &gate, float metres, uint32_t now,
                                 float psi = 0.0f) {
  gate.sample(metres, now, false);
  return gate.report(psi, now);
}

// Begin with two arrivals at the usual 10 Hz before the first decision.
static std::optional<float> start_reporting(RadarReportGate &gate, float metres, uint32_t now,
                                            float psi = 0.0f) {
  gate.sample(metres, now - 100, true);
  return step(gate, metres, now, psi);
}

static void feed_initial_frame(bench::Ld8001hReader &reader, uint32_t first_check) {
  const char *p = "R=000.810 F=000.810\n";
  while (*p) reader.feed(*p++, first_check - 100);
}

static void expect(std::optional<float> value, float metres) {
  assert(value && std::fabs(*value - metres) < 0.000001f);
}

static void idle_drawdown_reports_immediately_and_a_small_rebound_is_held() {
  RadarReportGate gate;
  expect(start_reporting(gate, 0.739f, 0, 2), 0.739f);
  // Water falls 5 mm, then appears to regain those 5 mm while idle.
  expect(step(gate, 0.744f, 1000, 2), 0.744f);
  assert(!step(gate, 0.739f, 2000, 2));
  // Still above the low-water mark. A second draw below it must go out.
  assert(!step(gate, 0.743f, 3000, 2));
  expect(step(gate, 0.745f, 4000, 2), 0.745f);
  assert(!step(gate, 0.736f, 5000, 20.0f));
  // A 10 mm refill from the last published distance bypasses the timer.
  expect(step(gate, 0.735f, 6000, 20.0f), 0.735f);
  expect(step(gate, 0.736f, 7000, NAN), 0.736f);
  assert(!step(gate, 0.735f, 8000, NAN));
  expect(step(gate, 0.726f, 9000, NAN), 0.726f);
  assert(!step(gate, 0.725f, 10000, 20.01f));  // Opens a new fill window.
}

static void idle_rules_apply_at_or_below_twenty_and_without_pressure() {
  const float pressures[] = {2.0f, 20.0f, NAN};
  for (float psi : pressures) {
    RadarReportGate draw, small_refill, large_refill;
    expect(start_reporting(draw, 0.739f, 0, psi), 0.739f);
    expect(start_reporting(small_refill, 0.739f, 0, psi), 0.739f);
    expect(start_reporting(large_refill, 0.739f, 0, psi), 0.739f);
    expect(step(draw, 0.744f, 1000, psi), 0.744f);
    expect(step(large_refill, 0.729f, 1000, psi), 0.729f);
    for (uint32_t t = 1000; t < 61000; t += 1000)
      assert(!step(small_refill, 0.734f, t, psi));
    expect(step(small_refill, 0.734f, 61000, psi), 0.734f);
  }
}

static void pressure_decisions_use_fresh_samples_even_when_ha_has_not_updated() {
  water_monitor::PressureLoop loop;
  RadarReportGate gate;
  assert(std::isnan(loop.latest_psi(0)));
  assert(loop.update(0.864f, 0).publish);
  assert(loop.latest_psi(0) == 20.0f);
  expect(start_reporting(gate, 1.000f, 0, loop.latest_psi(0)), 1.000f);
  assert(!step(gate, 0.999f, 1000, 20.0f));
  // One ADC count above 20 psi is invisible to the normal 1 psi gate.
  assert(!loop.update(0.864125f, 1990).publish);
  assert(!step(gate, 1.010f, 2000, loop.latest_psi(2000)));
  assert(std::isnan(loop.latest_psi(3000)));
  expect(step(gate, 1.001f, 3000, loop.latest_psi(3000)), 1.001f);
  loop.update(NAN, 3999);
  assert(!step(gate, 0.998f, 4000, loop.latest_psi(4000)));
  for (uint32_t now = 5000; now <= 8000; now += 1000) {
    loop.update(0.870f, now - 1);
    const auto r = step(gate, 0.998f, now, loop.latest_psi(now));
    if (now == 8000) expect(r, 0.998f);
    else assert(!r);
  }
}

static void sustained_refill_uses_each_filtered_frame_in_the_final_five_seconds() {
  // Same callback and observation sequence as the firmware. Feed frames at
  // 10 Hz so averaging only the one-second snapshots would give a wrong result.
  static RadarReportGate gate;
  bench::Ld8001hReader reader([](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    gate.sample(frame.filtered_metres, at, gap);
  });
  bench::RadarObservation obs;
  feed_initial_frame(reader, 0);
  for (uint32_t t = 0; t <= 61000; t += 100) {
    // The final 50 samples include 45 readings at 802 mm and 5 at 807 mm.
    const unsigned mm = t == 0 ? 810 : t <= 56000 ? 801 : t % 1000 == 0 ? 807 : 802;
    char frame[40];
    std::snprintf(frame, sizeof(frame), "R=001.999 F=000.%03u\r\n", mm);
    for (const char *p = frame; *p; ++p) reader.feed(*p, t);
    assert(!reader.poll_due(t));
    if (!reader.take_observation(t, obs)) continue;
    const auto out = gate.report(5.0f, t);
    if (t == 0) expect(out, 0.810f);
    else if (t < 61000) assert(!out);
    else expect(out, 0.8025f);
  }
  // The mean is the new reference, neither the last sample nor rounded mm.
  assert(!step(gate, 0.793f, 62000));
  expect(step(gate, 0.803f, 63000), 0.803f);
}

static void returning_to_baseline_restarts_the_minute_even_between_checks() {
  RadarReportGate gate;
  expect(start_reporting(gate, 0.810f, 0), 0.810f);
  for (uint32_t t = 1000; t < 61000; t += 1000) assert(!step(gate, 0.803f, t));
  gate.sample(0.810f, 60500, false);
  for (uint32_t t = 61000; t < 121000; t += 1000) assert(!step(gate, 0.802f, t));
  expect(step(gate, 0.802f, 121000), 0.802f);
  for (uint32_t t = 122000; t < 181000; t += 1000) assert(!step(gate, 0.802f, t));
  expect(step(gate, 0.802f, 181000), 0.802f);  // Unchanged heartbeat.
}

static void stale_gap_between_decisions_restarts_the_minute() {
  static RadarReportGate gate;
  bench::Ld8001hReader reader([](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    gate.sample(frame.filtered_metres, at, gap);
  });
  bench::RadarObservation obs;
  feed_initial_frame(reader, 0);
  for (uint32_t t = 0; t <= 123000; t += 1000) {
    // A new frame at exactly 3 s arrives before a NoData observation.
    if (t != 59000 && t != 60000) {
      const char *p = !t ? "R=000.810 F=000.810\n" :
                      t <= 62000 ? "R=000.802 F=000.802\n" : "R=000.796 F=000.796\n";
      while (*p) reader.feed(*p++, t);
    }
    assert(reader.take_observation(t, obs));
    const auto result = gate.report(0.0f, t);
    if (t == 0) expect(result, 0.810f);
    else if (t == 61000) assert(result && std::isnan(*result));
    else if (t == 62000) expect(result, 0.802f);
    else if (t < 123000) assert(!result);
    else expect(result, 0.796f);
  }
}

static void invalid_or_cached_frames_cannot_create_a_false_report() {
  RadarReportGate gate;
  assert(std::isnan(gate.report(NAN, 0).value()));
  assert(!gate.report(0, 1000));
  expect(start_reporting(gate, 0.905f, 2000), 0.905f);
  for (uint32_t t = 3000; t < 63000; t += 1000) assert(!step(gate, 0.901f, t));
  assert(!gate.report(30, 63000));
  assert(!gate.report(0, 64000));
  assert(std::isnan(gate.report(0, 65000).value()));
  assert(!step(gate, NAN, 66000));
  assert(!step(gate, 0.902f, 67000));
  expect(step(gate, 0.901f, 68000), 0.901f);
  assert(!step(gate, 0.900f, 69000));
}

static void immediate_rules_win_when_the_average_is_due_even_across_wrap() {
  constexpr uint32_t start = std::numeric_limits<uint32_t>::max() - 58000;
  for (unsigned scenario = 0; scenario < 4; ++scenario) {
    RadarReportGate gate;
    expect(start_reporting(gate, 0.810f, start), 0.810f);
    for (uint32_t t = 1000; t < 61000; t += 1000)
      assert(!step(gate, 0.804f, start + t));
    const auto end = start + 61000;
    if (scenario == 0) expect(step(gate, 0.811f, end), 0.811f);
    if (scenario == 1) expect(step(gate, 0.800f, end), 0.800f);
    if (scenario == 2) assert(!step(gate, 0.809f, end, 21.0f));
    if (scenario == 3) expect(step(gate, 0.809f, end), 0.805f);
  }
}

static void filling_blends_only_two_adjacent_blocks_even_across_wrap() {
  static RadarReportGate gate;
  static water_monitor::RadarFrameRate rate;
  bench::Ld8001hReader reader([](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    rate.frame(frame.filtered_metres);
    gate.sample(frame.filtered_metres, at, gap);
  });
  bench::RadarObservation obs;
  const uint32_t start = std::numeric_limits<uint32_t>::max() - 1200;
  assert(std::isnan(rate.last().hz()));
  rate.tick(start - 100);
  feed_initial_frame(reader, start);
  for (uint32_t t = 0; t <= 10000; t += 20) {
    const uint32_t now = start + t;
    rate.tick(now);
    if (t % 100 == 0) {
      // Each window has 27 repeated distances and three single-frame
      // excursions. The 1 Hz observations see only the excursions.
      const unsigned base = t <= 3000 ? 800 : 785;
      const unsigned mm = !t ? 810 : t % 1000 ? base : base + 15;
      char frame[40];
      std::snprintf(frame, sizeof(frame), "R=002.011 F=000.%03u\r\n", mm);
      for (const char *p = frame; *p; ++p) reader.feed(*p, now);
    }
    assert(!reader.poll_due(now));
    if (!reader.take_observation(now, obs)) continue;
    const auto r = gate.report(20.01f, now);
    if (!t) expect(r, 0.810f);
    // Trimming leaves 26 base frames and two excursions. Only the
    // second publication mixes bases, with twice the weight on 785.
    else if (t == 3000) expect(r, 0.800f + 0.030f / 28);
    else if (t == 6000) expect(r, 0.790f + 0.030f / 28);
    else if (t == 9000) expect(r, 0.785f + 0.030f / 28);
    else assert(!r);
  }
  assert(rate.last().frames == 100 && rate.last().valid == 100 && rate.last().hz() == 10);
  // The last mean is the new reference, including its fractional millimetre.
  assert(!step(gate, 0.777f, start + 11000, 20));
  expect(step(gate, 0.787f, start + 12000, 20), 0.787f);
}

static void dense_blocks_count_repeats_and_silence_clears_overlap() {
  RadarReportGate gate;
  expect(start_reporting(gate, 0.900f, 0, 30), 0.900f);
  // A dense group exceeds the 64-point idle history. After trimming,
  // the remaining 900 mm reading has the same weight as each repeat.
  for (uint32_t t = 1; t <= 98; ++t) gate.sample(0.800f, t, false);
  assert(!gate.report(30, 1000));
  assert(!gate.report(30, 2000));
  gate.sample(NAN, 2700, false);
  gate.sample(0.900f, 2900, false);
  expect(step(gate, 0.900f, 3000, 30), 0.800f + 0.100f / 98);
  assert(!step(gate, 0.850f, 4000, 30));
  assert(!gate.report(30, 5000));
  assert(!gate.report(30, 6000));  // No fresh frame at the deadline.
  assert(!step(gate, 0.820f, 6500, 30));
  assert(!step(gate, 0.830f, 8000, 30));
  expect(step(gate, 0.840f, 9000, 30), 0.830f);
}

static void trim_requires_ten_valid_frames_and_removes_one_of_each_extreme() {
  for (int n : {9, 10}) {
    RadarReportGate gate;
    expect(start_reporting(gate, 0.800f, 0, 30), 0.800f);
    for (int i = 1; i < n; ++i) gate.sample(i == 1 ? 0.700f : 0.800f, i * 300, false);
    gate.sample(NAN, 2800, false);
    expect(step(gate, 0.990f, 3000, 30), n == 9 ? 0.810f : 0.800f);
  }
}

static void overlap_survives_one_miss_but_never_crosses_a_mode_change_or_loss() {
  RadarReportGate gate;
  expect(start_reporting(gate, 0.800f, 0, 30), 0.800f);
  for (int t = 1000; t <= 6000; t += 1000) {
    // A pressurized flush can still have real drawdown.
    float mm = t <= 3000 ? 800 : t == 5000 ? NAN : 830;
    auto report = step(gate, mm / 1000, t, 30);
    if (t == 3000) expect(report, 0.800f);
    else if (t == 6000) expect(report, 0.820f);
    else assert(!report);
  }
  assert(!gate.report(NAN, 7000));  // Pressure alone adds no observation.
  assert(!step(gate, 0.850f, 8000, 30));
  assert(!step(gate, 0.850f, 9000, 30));
  assert(!step(gate, 0.850f, 10000, 30));
  expect(step(gate, 0.850f, 11000, 30), 0.850f);
  assert(!step(gate, NAN, 12000, 30));
  assert(std::isnan(step(gate, NAN, 13000, 30).value()));
  assert(!step(gate, 0.700f, 14000, 30));
  expect(step(gate, 0.700f, 15000, 30), 0.700f);
  assert(!step(gate, 0.700f, 16000, 30));
  assert(!step(gate, 0.700f, 17000, 30));
  expect(step(gate, 0.700f, 18000, 30), 0.700f);
}

static void loss_recovery_and_pressure_transitions_clear_incomplete_windows() {
  RadarReportGate gate;
  expect(start_reporting(gate, 0.800f, 0, 30), 0.800f);
  assert(!step(gate, 0.600f, 1000, 30));
  gate.sample(NAN, 1800, false);
  assert(std::isnan(step(gate, NAN, 2000, 30).value()));
  for (uint32_t t = 2700; t < 3000; t += 100) gate.sample(0.810f, t, false);
  expect(step(gate, 0.810f, 3000, 30), 0.810f);
  assert(!step(gate, 0.500f, 4000, 30));
  gate.sample(0.850f, 7000, true);
  assert(std::isnan(gate.report(30, 7000).value()));
  expect(step(gate, 0.700f, 8000, 30), 0.700f);
  assert(!step(gate, 0.800f, 9000, 30));
  assert(!step(gate, 0.900f, 10000, 30));
  expect(step(gate, 0.700f, 11000, 30), 0.800f);
  assert(!step(gate, 0.780f, 12000, 30));
  // Exactly 20 psi resumes immediate drawdown and starts a new idle hold.
  expect(step(gate, 0.801f, 13000, 20), 0.801f);
  assert(!step(gate, 0.795f, 14000, 21));
  assert(!step(gate, 0.795f, 15000, 21));
  for (uint32_t t = 16000; t < 76000; t += 1000) assert(!step(gate, 0.795f, t, 20));
  expect(step(gate, 0.795f, 76000, 20), 0.795f);
}

static void frame_rate_distinguishes_invalid_frames_from_no_input() {
  water_monitor::RadarFrameRate rate;
  rate.tick(25);
  rate.frame(0.900f);
  rate.frame(NAN);
  rate.tick(10024);
  assert(rate.last().duration_ms == 0);
  rate.tick(10125);
  assert(rate.last().frames == 2 && rate.last().valid == 1);
  assert(std::fabs(rate.last().hz() - 2.0f / 10.1f) < 0.00001f);
  rate.tick(20125);
  assert(rate.last().frames == 0 && rate.last().hz() == 0);
}

int main() {
  idle_drawdown_reports_immediately_and_a_small_rebound_is_held();
  idle_rules_apply_at_or_below_twenty_and_without_pressure();
  filling_blends_only_two_adjacent_blocks_even_across_wrap();
  dense_blocks_count_repeats_and_silence_clears_overlap();
  trim_requires_ten_valid_frames_and_removes_one_of_each_extreme();
  overlap_survives_one_miss_but_never_crosses_a_mode_change_or_loss();
  loss_recovery_and_pressure_transitions_clear_incomplete_windows();
  frame_rate_distinguishes_invalid_frames_from_no_input();
  pressure_decisions_use_fresh_samples_even_when_ha_has_not_updated();
  sustained_refill_uses_each_filtered_frame_in_the_final_five_seconds();
  returning_to_baseline_restarts_the_minute_even_between_checks();
  stale_gap_between_decisions_restarts_the_minute();
  invalid_or_cached_frames_cannot_create_a_false_report();
  immediate_rules_win_when_the_average_is_due_even_across_wrap();
  std::puts("Radar reporting scenarios passed");
}
