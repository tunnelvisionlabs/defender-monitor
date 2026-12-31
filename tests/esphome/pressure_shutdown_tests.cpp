#include "pressure_replay.h"

#include <cmath>
#include <cstdio>

static void startup_and_fault_surges_are_not_shutdowns() {
  Replay r;
  r.through(500, 20);
  r.through(3950, 60);
  r.through(4000, 25);
  r.through(6950, 35);
  r.through(15000, 60);
  assert(r.loop.recognition().state == Replay::State::FaultSurge);
  assert(!r.loop.shutdown().trace().number);
}

static void a_slow_ramp_needs_a_continuous_one_second_comparison() {
  enum Scenario { Boundary, TooSlow, Invalid };
  for (auto scenario : {Boundary, TooSlow, Invalid}) {
    Replay r;
    r.run(45);
    if (scenario == TooSlow) r.sample(45.5f);
    for (int i = 1; i <= 20; ++i) {
      r.sample(scenario == Invalid && i == 10 ? NAN : 45 + i * 0.5f);
      assert(r.loop.shutdown().active() == (scenario == Boundary && i == 20));
    }
  }
  for (uint32_t gap : {150, 151}) {
    Replay r;
    r.run();
    r.next = 15000 + gap;
    r.sample(60);
    assert(r.loop.shutdown().active() == (gap == 150));
  }
  Replay r;
  r.run(40);
  r.through(17000, 54.5f);  // Rise alone.
  r.through(20000, 59);     // Endpoint alone.
  assert(!r.loop.shutdown().trace().number);
}

static void one_burst_spans_startup_completion_and_the_later_rebound() {
  Replay r;
  r.engage();
  r.through(12000, 56);
  const auto &stop = r.loop.shutdown();
  // The initial step is already above the endpoint. The shutdown clock
  // starts halfway through a startup publication slot.
  for (uint32_t ms = 0; ms <= 20000; ms += 50) {
    const auto reading = r.sample(ms == 0 ? 66 : ms < 10000 ? 25 : 60);
    assert(reading.publish == (ms % 100 == 0));
    assert(stop.active() == (ms < 20000));
  }
  assert(r.loop.startup().number() == 1 && r.loop.startup().trace().complete);
  const auto &trace = stop.trace();
  assert(trace.number == 1 && trace.complete && trace.count == 441);
  assert(trace.points[0].offset_ms == -2000 && trace.points[0].psi == 56);
  assert(trace.points[40].offset_ms == 0 && trace.points[40].psi == 66);
  assert(trace.points[240].offset_ms == 10000 && trace.points[240].psi == 60);
  assert(trace.points[440].offset_ms == 20000);
  // The ordinary 1 Hz limit resumes. A later rise on the same attempt
  // must not overwrite the saved shutdown.
  for (int i = 1; i <= 20; ++i) assert(r.sample(72).publish == (i == 20));
  assert(!stop.active() && trace.count == 441);
}

static void invalid_samples_and_gaps_remain_visible_at_their_actual_offsets() {
  Replay r;
  r.run();
  r.sample(NAN);
  r.through(16500, 40);
  r.sample(60);
  assert(r.sample(NAN).publish);
  assert(!r.sample(NAN).publish);
  assert(r.sample(37).publish);
  r.next += 200;
  r.through(36500, 25);
  assert(r.loop.shutdown().active());
  r.next += 19;
  r.sample(25);
  const auto &trace = r.loop.shutdown().trace();
  assert(!r.loop.shutdown().active() && !trace.complete);
  assert(trace.points[10].offset_ms == -1500 && std::isnan(trace.points[10].psi));
  assert(trace.points[41].offset_ms == 50 && std::isnan(trace.points[41].psi));
  assert(trace.points[44].offset_ms == 400 && trace.points[44].psi == 25);
  assert(trace.points[trace.count - 1].offset_ms == 20019);
}

static void too_many_samples_cannot_overrun_or_extend_the_capture() {
  Replay r;
  r.run();
  for (uint32_t ms = 0; ms <= 20000; ms += 25) {
    r.next = 15050 + ms;
    r.sample(60);
  }
  const auto &trace = r.loop.shutdown().trace();
  assert(!r.loop.shutdown().active() && !trace.complete);
  assert(trace.count == trace.points.size() && trace.points[40].offset_ms == 0);
}

static void live_edits_only_affect_the_next_run_after_direct_decay() {
  for (bool edit_rise : {false, true}) {
    Replay r;
    r.run(49.5f);
    auto &settings = r.loop.settings();
    if (edit_rise) settings.shutdown_rise = 12;
    else settings.shutdown_threshold = 62;
    r.sample(61);  // The 11.5 psi step still meets the frozen defaults.
    assert(r.loop.shutdown().active());
    r.through(35050, 7);
    r.retry();
    r.run(49.5f);
    settings.shutdown_rise = 10;
    settings.shutdown_threshold = 55;
    r.sample(61);
    const auto &stop = r.loop.shutdown();
    assert(!stop.active() && stop.trace().number == 1 && stop.trace().complete);
    r.sample(62);
    assert(stop.active() && stop.trace().number == 2);
    assert(r.loop.startup().trace().number == 2 && r.loop.startup().trace().complete);
    assert(r.loop.startup().previous_trace().number == 1);
  }
}

int main() {
  startup_and_fault_surges_are_not_shutdowns();
  a_slow_ramp_needs_a_continuous_one_second_comparison();
  one_burst_spans_startup_completion_and_the_later_rebound();
  invalid_samples_and_gaps_remain_visible_at_their_actual_offsets();
  too_many_samples_cannot_overrun_or_extend_the_capture();
  live_edits_only_affect_the_next_run_after_direct_decay();
  std::puts("Pressure shutdown scenarios passed");
}
