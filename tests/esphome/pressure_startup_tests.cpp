#include "pressure_loop.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using water_monitor::PressureLoop;
using water_monitor::PressureStartup;
using Event = PressureStartup::Event;

static float volts(float psi) { return 0.480f + psi * 0.0192f; }
static bool near(float a, float b) { return std::fabs(a - b) < 0.001f; }

// Include enough idle history to wrap the pre-trigger ring several times.
static void idle_until(PressureLoop &loop, uint32_t rise) {
  for (uint32_t remaining = 8000; remaining > 0; remaining -= 50) {
    const auto r = loop.update(remaining > 2000 ? volts(0.8f) : 0.479f, rise - remaining);
    assert(r.event == Event::None);
  }
}

static void pressure_trace_and_ha_cadence_use_elapsed_time(uint32_t rise) {
  PressureLoop loop;
  idle_until(loop, rise);
  int reports = 0;
  for (uint32_t t = 0; t < 15000; t += 50) {
    // One 50 ms dip between live HA reports must still affect the minimum.
    const float psi = t == 5050 ? 12 : t < 3000 ? 55 : t < 5000 ? 50 :
                      t < 13000 ? 38 : 42;
    const auto r = loop.update(volts(psi), rise + t);
    assert(r.event == (t == 0 ? Event::Started : Event::None));
    assert(r.publish == (t % 100 == 0));
    if (r.publish) ++reports;
  }
  assert(reports == 150);
  const auto end = loop.update(volts(44), rise + 15000);
  assert(end.event == Event::Finished && end.publish);
  const auto &c = loop.startup();
  assert(!c.active() && c.number() == 1 && c.size() == 340);
  assert(c.point(0).offset_ms == -2000 && c.point(39).offset_ms == -50);
  assert(c.point(40).offset_ms == 0 && c.point(339).offset_ms == 14950);
  const auto &s = c.summary();
  assert(s.complete && s.valid == 300 && s.invalid == 0 && s.max_gap_ms == 50);
  assert(near(s.before, 0) && near(s.peak, 55) && near(s.reference, 50));
  assert(near(s.minimum, 12) && near(s.minimum_s, 5.05f));
  assert(near(s.drop, 38) && near(s.late, 42));
  assert(!loop.update(volts(47), rise + 15050).publish);
  assert(!loop.update(volts(44.4f), rise + 16000).publish);
  assert(loop.update(volts(46), rise + 16050).publish);
  assert(!loop.update(volts(46), rise + 76000).publish);
  assert(loop.update(volts(46), rise + 76050).publish);
  assert(c.number() == 1 && c.size() == 340);
}

static void boot_noise_gaps_and_loop_recovery_do_not_trigger() {
  PressureLoop loop;
  assert(loop.update(volts(50), 0).event == Event::None);
  for (uint32_t t = 50; t < 2000; t += 50) loop.update(0.48f, t);
  assert(loop.update(volts(50), 2000).event == Event::None);
  idle_until(loop, 11000);
  assert(loop.update(volts(4.9f), 11000).event == Event::None);
  assert(loop.update(NAN, 11050).publish);
  assert(loop.update(volts(50), 11100).event == Event::None);
  idle_until(loop, 20000);
  assert(loop.update(volts(50), 20500).event == Event::None);
  assert(loop.startup().number() == 0);
  idle_until(loop, 30000);
  assert(loop.update(volts(2), 30000).event == Event::None);
  assert(loop.update(volts(5), 30050).event == Event::Started);
}

static void residual_flush_pressure_arms_without_zeroing_or_starting_capture() {
  PressureLoop loop;
  for (uint32_t t = 0; t <= 2000; t += 50) {
    const float residual = t % 100 == 0 ? 2.5f : 2.0f;
    const auto r = loop.update(volts(residual), t);
    assert(near(r.psi, residual) && r.event == Event::None);
  }
  assert(loop.update(volts(4.9f), 2050).event == Event::None);
  assert(loop.update(volts(5), 2100).event == Event::Started);
  assert(loop.startup().number() == 1);
  assert(near(loop.startup().point(0).psi, 2.5f));
}

static void pressure_above_three_restarts_the_idle_timer_before_arming() {
  PressureLoop loop;
  for (uint32_t t = 0; t <= 3000; t += 50) {
    const float psi = t == 1500 ? 3.01f : 3.0f;
    assert(loop.update(volts(psi), t).event == Event::None);
  }
  assert(loop.update(volts(5), 3050).event == Event::None);
  for (uint32_t t = 3100; t <= 5100; t += 50) {
    assert(loop.update(volts(3), t).event == Event::None);
  }
  assert(loop.update(volts(5), 5150).event == Event::Started);
}

static void early_collapse_records_zero_and_requires_fresh_idle_for_retrigger() {
  PressureLoop loop;
  idle_until(loop, 10000);
  for (uint32_t t = 0; t < 15000; t += 50) {
    const auto r = loop.update(t < 950 || t >= 8500 ? volts(30) : 0.479f, 10000 + t);
    if (t == 950) assert(r.psi == 0 && r.publish);
    assert(r.event == (t == 0 ? Event::Started : Event::None));
  }
  assert(loop.update(volts(30), 25000).event == Event::Finished);
  const auto &s = loop.startup().summary();
  assert(s.complete && s.minimum == 0 && s.minimum_s == 5 && s.reference == 0);
  assert(near(s.peak, 30) && near(s.late, 30));
  for (uint32_t t = 25050; t < 30000; t += 50) loop.update(volts(30), t);
  assert(loop.startup().number() == 1);
  idle_until(loop, 40000);
  assert(loop.update(volts(20), 40000).event == Event::Started);
  assert(loop.startup().number() == 2 && loop.startup().size() == 41);
  assert(loop.update(NAN, 40050).publish);
  assert(!loop.update(NAN, 40100).publish);
  assert(loop.update(volts(20), 40150).publish);
  for (uint32_t t = 40200; t < 55000; t += 50) loop.update(volts(20), t);
  assert(loop.update(volts(20), 55000).event == Event::Finished);
  assert(!s.complete && s.valid == 298 && s.invalid == 2 && s.max_gap_ms == 150);
  assert(std::isnan(s.minimum) && std::isnan(s.drop) && std::isnan(s.late));
  assert(std::isnan(loop.startup().point(41).psi));
}

static void missed_deadlines_cannot_be_interpreted_as_healthy_coverage() {
  for (int scenario = 0; scenario < 4; ++scenario) {
    PressureLoop loop;
    idle_until(loop, 10000);
    for (uint32_t t = 0; t < 15000; t += 50) {
      if (scenario == 0 && t >= 5000 && t < 5250) continue;  // missed dip
      if (scenario == 1 && t >= 14800) continue;             // missing tail
      if (scenario == 2 && t % 250 == 50) continue;         // only 16 Hz
      const bool failed = scenario == 3 && t >= 1000;
      loop.update(failed ? NAN : volts(40), 10000 + t);
    }
    assert(loop.update(NAN, 25000).event == Event::Finished);
    const auto &s = loop.startup().summary();
    assert(!s.complete && std::isnan(s.reference) && std::isnan(s.peak));
    if (scenario == 0) assert(s.max_gap_ms == 300);
    if (scenario == 1) assert(s.max_gap_ms == 250);
    if (scenario == 2) assert(s.valid == 240 && s.max_gap_ms == 100);
    if (scenario == 3) assert(s.invalid == 280 && s.max_gap_ms == 14050);
  }
}

static void jitter_retains_real_offsets_and_does_not_backfill_ha_updates() {
  PressureLoop loop;
  idle_until(loop, 10000);
  int reports = 0;
  for (uint32_t t = 0; t < 15000; t += 50) {
    const uint32_t actual = t + ((t % 200 == 100) ? 15 : 0);
    if (loop.update(volts(actual < 5000 ? 30 : 40), 10000 + actual).publish) ++reports;
  }
  loop.update(volts(40), 25020);
  const auto &c = loop.startup();
  assert(reports == 150 && c.point(42).offset_ms == 115);
  assert(c.summary().complete && c.summary().max_gap_ms == 65);
  assert(near(c.summary().drop, -10));  // Pressure rose above the reference.
}

// Feed an uninterrupted sequence at the nominal ADC cadence. A waiting
// interval of any length must be quiet even across a millis() wrap.
static void wait_at(PressureLoop &loop, uint32_t &now, float psi, uint32_t duration) {
  for (uint32_t t = 0; t < duration; t += 50, now += 50) {
    assert(loop.update(volts(psi), now).event == Event::None);
  }
}

static void capture_at(PressureLoop &loop, uint32_t &now, float rise, float tail,
                       uint32_t expected_number) {
  const auto &capture = loop.startup();
  for (uint32_t t = 0; t < 15000; t += 50, now += 50) {
    const auto reading = loop.update(volts(t == 0 ? rise : tail), now);
    assert(reading.event == (t == 0 ? Event::Started : Event::None));
    assert(reading.publish == (t % 100 == 0));
    assert(capture.active() && capture.number() == expected_number);
    assert(capture.previous_trace().number == expected_number - 1);
  }
  const auto end = loop.update(volts(tail), now);
  now += 50;
  assert(end.event == Event::Finished && end.publish);
  assert(capture.trace().complete && capture.size() == 340);
  assert(near(capture.point(40).psi, rise));
  assert(capture.summary().valid == 300);
}

static void successive_retries_preserve_the_preceding_trace_across_long_backoffs() {
  PressureLoop loop;
  uint32_t now = std::numeric_limits<uint32_t>::max() - 30000;
  idle_until(loop, now);
  const auto &capture = loop.startup();
  assert(!capture.previous_trace().number && !capture.trace().number);
  capture_at(loop, now, 26, 19, 1);
  wait_at(loop, now, 16, 4000);
  wait_at(loop, now, 14, 10000);
  wait_at(loop, now, 7.25f, 7450);
  capture_at(loop, now, 33, 40, 2);
  assert(near(capture.summary().before, 7.25f));
  assert(capture.previous_trace().complete && capture.previous_trace().count == 340);
  assert(near(capture.previous_trace().points[40].psi, 26));
  assert(near(capture.previous_trace().points[339].psi, 19));

  wait_at(loop, now, 12, 180000);
  wait_at(loop, now, 19.99f, 100);
  capture_at(loop, now, 20, 39, 3);
  assert(near(capture.previous_trace().points[40].psi, 33));
  wait_at(loop, now, 15, 600000);
  capture_at(loop, now, 35, 38, 4);
  // No further pressure recovery, even if the controller stays off for hours.
  wait_at(loop, now, 8, 7200000);
  assert(capture.number() == 4 && !capture.active());
  // A return to true idle restores the normal earlier trigger.
  wait_at(loop, now, 3, 2050);
  assert(loop.update(volts(5), now).event == Event::Started);
}

static void retry_requires_a_pressurized_start_and_continuous_low_readings() {
  PressureLoop loop;
  uint32_t now = 10000;
  wait_at(loop, now, 8, 5000);  // Residual pressure at boot is insufficient.
  wait_at(loop, now, 35, 5000);
  wait_at(loop, now, 2, 3000);
  capture_at(loop, now, 5, 18, 1);
  wait_at(loop, now, 10, 4000);
  wait_at(loop, now, 35, 5000);  // The first trace never reached 20 psi.
  wait_at(loop, now, 2, 3000);
  capture_at(loop, now, 20, 40, 2);

  wait_at(loop, now, 15.01f, 10000);
  wait_at(loop, now, 20, 3000);
  wait_at(loop, now, 15, 2000);  // First to last low reading spans 1950 ms.
  wait_at(loop, now, 15.01f, 50);
  wait_at(loop, now, 10, 1000);
  wait_at(loop, now, 38, 5000);
  wait_at(loop, now, 10, 3000);
  wait_at(loop, now, NAN, 50);
  wait_at(loop, now, 40, 5000);
  wait_at(loop, now, 10, 3000);
  now += 101;  // 151 ms between adjacent samples disarms the retry.
  wait_at(loop, now, 40, 5000);
  wait_at(loop, now, 15, 2050);
  wait_at(loop, now, 19, 100);
  assert(loop.update(volts(20), now).event == Event::Started);
  assert(loop.startup().number() == 3);
}

int main() {
  pressure_trace_and_ha_cadence_use_elapsed_time(10000);
  pressure_trace_and_ha_cadence_use_elapsed_time(std::numeric_limits<uint32_t>::max() - 2500);
  pressure_trace_and_ha_cadence_use_elapsed_time(500);
  boot_noise_gaps_and_loop_recovery_do_not_trigger();
  residual_flush_pressure_arms_without_zeroing_or_starting_capture();
  pressure_above_three_restarts_the_idle_timer_before_arming();
  early_collapse_records_zero_and_requires_fresh_idle_for_retrigger();
  missed_deadlines_cannot_be_interpreted_as_healthy_coverage();
  jitter_retains_real_offsets_and_does_not_backfill_ha_updates();
  successive_retries_preserve_the_preceding_trace_across_long_backoffs();
  retry_requires_a_pressurized_start_and_continuous_low_readings();
  std::puts("Pressure startup scenarios passed");
}
