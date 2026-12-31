#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using State = water_monitor::OperatingState;
using Outcome = water_monitor::RefillOutcome;
using Flush = water_monitor::PressureFlush::State;

static void expect(const CycleFake &f, State state, Outcome outcome) {
  assert(f.result().state == state && f.result().outcome == outcome);
}

static void a_retry_supersedes_early_failure_and_dates_a_later_fault_at_onset() {
  CycleFake f;
  f.idle();
  expect(f, State::Idle, Outcome::Unknown);
  f.start();
  expect(f, State::Starting, Outcome::InProgress);
  f.hold(38, 3150);
  f.sample(15);
  expect(f, State::Fault, Outcome::Interrupted);
  assert(f.result().endpoint_ms == f.now && f.pressure.startup().active());
  f.hold(7, 13800);  // Capture closes at +15 s. Residual pressure arms the retry.
  expect(f, State::Fault, Outcome::Interrupted);
  f.sample(20);
  expect(f, State::Starting, Outcome::InProgress);
  assert(f.diag.attempt() == 2 && !f.result().endpoint_ms);
  const auto start = f.now;
  f.engage();
  expect(f, State::Running, Outcome::InProgress);
  assert(!f.result().sustained);
  f.hold(35, 2000);
  f.sample(40);
  f.hold(46, 250);
  f.sample(50);
  expect(f, State::Running, Outcome::InProgress);
  assert(!f.result().endpoint_ms);
  f.sample(51);
  expect(f, State::Fault, Outcome::Interrupted);
  assert(f.now == start + 7400 && f.result().endpoint_ms == start + 7000);
  f.sample(65);
  assert(f.result().endpoint_ms == start + 7000);
}

static void running(CycleFake &f) {
  f.idle();
  f.start();
  f.engage();
  f.run();
  expect(f, State::Running, Outcome::InProgress);
  assert(f.result().sustained && !f.result().recovered);
}

// Three actual reports at -6, -3, and 0 seconds from the same pressure step.
static void shutdown(CycleFake &f, double first, double middle, double last) {
  f.observe(first);
  f.hold(40, 3000);
  f.observe(middle);
  f.hold(40, 2950);
  f.sample(60, 50, last);
  assert(f.result().endpoint_ms == f.now && f.pressure.flush().state == Flush::Pause);
}

static void interruption_overrides_flush_and_idle_without_hiding_pressure() {
  for (bool full : {true, false}) {
    CycleFake f;
    running(f);
    if (full) shutdown(f, 97, 97.1, 97);
    else shutdown(f, 96.9, 99, 96.9);
    const auto stop = f.now;
    const auto outcome = full ? Outcome::Completed : Outcome::Interrupted;
    expect(f, full ? State::WaitingForFlush : State::Fault, outcome);
    f.sample(70);  // The peak and later withdrawal cannot move the endpoint.
    f.hold(25, 9900);
    f.sample(38, 50, 95);
    f.hold(38, 950);
    expect(f, full ? State::WaitingForFlush : State::Fault, outcome);
    f.sample(53);
    assert(f.now == stop + 11000 && f.pressure.flush().state == Flush::Repressurizing);
    expect(f, full ? State::Flushing : State::Fault, outcome);
    f.sample(15);
    assert(f.diag.attempt() == 1 && f.pressure.flush().state == Flush::Finished);
    expect(f, full ? State::Idle : State::Fault, outcome);
    f.sample(NAN);
    expect(f, State::Unknown, outcome);
    assert(f.result().endpoint_ms == stop);
  }
}

static void a_two_step_shutdown_freezes_only_levels_observed_through_the_trigger() {
  for (int offset : {-50, 0, 20, 49, 50, 51}) {
    CycleFake f;
    f.idle();
    f.observe(95.5);
    f.start();
    f.engage();
    f.run();
    f.sample(NAN);
    for (int i = 0; i < 7; ++i) {
      f.hold(40, 3000);
      f.observe(96.30 + 0.15 * i);
    }
    // The earliest final report is exactly 6 s after the first high.
    // Only the full 40 -> 49 -> 56 sequence supplies the 10 psi rise.
    f.hold(40, 3000);
    const auto stop = f.now + 100;
    if (offset == -50) f.observe(97.35);
    if (offset == 0) f.sample(49, 50, 97.35);
    else f.sample(49);
    if (offset == 20) {
      f.now += 20;
      f.observe(97.35);
    }
    if (offset < 49) {
      f.sample(56, static_cast<uint32_t>(stop - f.now));
    } else {
      f.sample(56, 50, 97.35, offset - 50);
    }
    assert(f.diag.phase() == water_monitor::PressureDiagnostics::Phase::Pause);
    if (offset == 51) {
      assert(f.result().outcome == Outcome::Unknown);
      continue;
    }
    expect(f, State::WaitingForFlush, Outcome::Completed);
    assert(f.result().endpoint_ms == stop);
    f.hold(25, 9950);
    f.sample(38);
    f.hold(46, 1000);
    expect(f, State::Flushing, Outcome::Completed);
    // Let all high reports age out of the 90 s window during the flush.
    for (int i = 1; i <= 34; ++i) {
      f.hold(46, 3000);
      f.observe(97.35 - 0.06 * i);
    }
    f.sample(7);
    f.hold(7, 21000);
    expect(f, State::Idle, Outcome::Completed);
    assert(f.diag.attempt() == 1 && f.result().endpoint_ms == stop);
    assert(f.watch.result().requested == false && f.watch.result().overdue == false);
  }
}

static void uncorroborated_or_broken_support_leaves_completion_unknown() {
  enum Case { LoneHigh, Missing, Restored, Geometry, Cached, Unset, InvalidThreshold };
  for (auto test : {LoneHigh, Missing, Restored, Geometry, Cached, Unset, InvalidThreshold}) {
    CycleFake f(test == Unset ? 0 : test == InvalidThreshold ? 3 : 100);
    running(f);
    if (test == LoneHigh) shutdown(f, 96.8, 96.9, 97);
    else if (test == Missing) shutdown(f, 97, 97, NAN);
    else if (test == Restored) shutdown(f, 97, NAN, 97);
    else if (test == Cached) {
      f.observe(97);
      f.hold(40, 5950);
      f.sample(60);
      ++f.now;
      f.update();  // No tied report arrived to corroborate the cached high.
    } else {
      f.observe(97);
      f.hold(40, 3000);
      if (test == Geometry) {
        ++f.level.revision;
        ++f.level.series;
      }
      f.observe(97);
      f.hold(40, 2950);
      f.sample(60, 50, 97);
    }
    expect(f, State::WaitingForFlush, Outcome::Unknown);
    f.sample(15);
    expect(f, State::Idle, Outcome::Unknown);
  }
}

static void shutdown_requires_recent_evidence_and_freezes_before_an_unresolved_plateau() {
  for (int age : {6000, 6050}) {
    CycleFake f;
    running(f);
    f.observe(97);
    f.hold(40, 6000);
    f.observe(97);
    f.hold(40, age - 50);
    f.sample(60);
    const auto stop = f.now;
    assert(!f.result().endpoint_ms);
    ++f.now;
    f.update();
    // The six-second cutoff still uses the pressure time, even though
    // the monitor waited for a possible report in the same millisecond.
    assert(f.result().endpoint_ms == stop);
    const auto result = age == 6000 ? Outcome::Completed : Outcome::Unknown;
    expect(f, State::WaitingForFlush, result);
    f.hold(55, 20000);
    expect(f, State::Unknown, result);
  }
}

static void edits_and_the_previous_peak_do_not_reclassify_a_new_attempt() {
  for (bool edit_full : {false, true}) {
    CycleFake f;
    f.idle();
    f.start();
    TemplateNumberFake setting{edit_full ? 100.f : 3.f};
    auto &field = edit_full ? f.cycle.full : f.cycle.tolerance;
    setting.request(edit_full ? 101 : 0, [&](float value) { assert(field.edit(setting, value)); });
    f.engage();
    f.run();
    shutdown(f, 97, 97.1, 97);
    expect(f, State::WaitingForFlush, Outcome::Completed);
    f.sample(15);
    assert(f.pressure.flush().state == Flush::DirectDecay);
    expect(f, State::Idle, Outcome::Completed);
    f.hold(7, 2000);
    f.sample(20);
    expect(f, State::Starting, Outcome::InProgress);
    assert(f.diag.attempt() == 2 && !f.result().endpoint_ms);
    f.engage();
    f.run();
    shutdown(f, 97, 97.1, 97);
    expect(f, State::Fault, Outcome::Interrupted);
  }
}

static void a_direct_low_return_can_end_a_run_without_a_surge() {
  CycleFake f;
  running(f);
  f.observe(97);
  f.hold(40, 6000);
  f.observe(97);
  f.hold(7, 2050);
  assert(f.pressure.flush().state == Flush::None);
  const auto stop = f.now;
  f.sample(7);  // The next conversion also settles an unmatched low.
  assert(f.result().endpoint_ms == stop);
  expect(f, State::Idle, Outcome::Completed);
}

int main() {
  a_retry_supersedes_early_failure_and_dates_a_later_fault_at_onset();
  interruption_overrides_flush_and_idle_without_hiding_pressure();
  a_two_step_shutdown_freezes_only_levels_observed_through_the_trigger();
  uncorroborated_or_broken_support_leaves_completion_unknown();
  shutdown_requires_recent_evidence_and_freezes_before_an_unresolved_plateau();
  edits_and_the_previous_peak_do_not_reclassify_a_new_attempt();
  a_direct_low_return_can_end_a_run_without_a_surge();
  std::puts("Observed refill cycle scenarios passed");
}
