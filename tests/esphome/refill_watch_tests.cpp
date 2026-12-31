#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using Reason = water_monitor::RefillReason;
using State = water_monitor::OperatingState;
using Outcome = water_monitor::RefillOutcome;

static void expect(const CycleFake &f, std::optional<bool> requested, std::optional<bool> overdue,
                   Reason reason, double remaining = NAN) {
  const auto &r = f.watch.result();
  assert(r.requested == requested && r.overdue == overdue && r.reason == reason);
  assert(std::isnan(remaining) ? std::isnan(r.remaining_s) : r.remaining_s == remaining);
}

static void clear_baseline(CycleFake &f) {
  f.idle();
  f.observe(97);
  f.hold(0, 5950);
  f.sample(0, 50, 97);
  expect(f, false, false, Reason::None);
}

static void cold_idle_needs_two_fresh_highs_before_a_partial_draw_is_known_clear() {
  CycleFake f;
  f.idle();
  f.observe(65);
  expect(f, {}, {}, Reason::Unknown);
  f.sample(0, 50, 97);
  f.hold(0, 6000);
  expect(f, {}, {}, Reason::Unknown);
  f.observe(97);
  assert(!f.result().endpoint_ms);
  expect(f, false, false, Reason::None);
  f.sample(0, 50, 40.1);
  f.hold(0, 60000);
  f.observe(40.001);
  f.hold(0, 60000);
  expect(f, false, false, Reason::None);
}

static void crossing_again_and_client_absence_cannot_extend_a_pending_start() {
  CycleFake f;
  clear_baseline(f);
  f.sample(0, 50, 40);
  expect(f, true, false, Reason::AwaitingStart, 120);
  f.sample(0, 50, 40.1);
  expect(f, true, false, Reason::AwaitingStart, 120);
  // The sampler keeps running without any client reads or publications.
  f.hold(0, 59950);
  f.observe(40);
  f.hold(0, 59000);
  expect(f, true, false, Reason::AwaitingStart, 1);
  f.hold(0, 950);
  expect(f, true, false, Reason::AwaitingStart, 1);
  f.sample(0);
  expect(f, true, true, Reason::FailedToStart, 0);
  f.observe(97);
  f.hold(0, 6000);
  f.observe(97);
  assert(f.result().high_idle);
  expect(f, true, true, Reason::FailedToStart, 0);
}

// Time zero is the low level report. Collapse 3.2 s after the rise.
static void interrupt_at(CycleFake &f, uint32_t stop_ms) {
  clear_baseline(f);
  f.sample(0, 50, 40);
  if (stop_ms > 60000) {
    f.hold(0, 60000);
    f.observe(40);
    stop_ms -= 60000;
  }
  f.hold(0, stop_ms - 3250);
  f.start();
  f.hold(38, 3150);
  f.sample(15);
  assert(f.result().state == State::Fault);
}

static void a_retry_at_45_s_clears_the_50_s_alarm_only_at_60_s() {
  CycleFake f;
  interrupt_at(f, 30000);
  expect(f, true, false, Reason::StoppedBeforeFull, 20);
  f.hold(7, 14950);
  f.start();
  assert(f.result().state == State::Starting);
  expect(f, true, false, Reason::StoppedBeforeFull, 5);
  f.hold(38, 4950);
  expect(f, true, false, Reason::StoppedBeforeFull, 1);
  f.sample(28);
  expect(f, true, true, Reason::StoppedBeforeFull, 0);
  f.hold(40, 9950);
  assert(f.result().sustained);
  expect(f, true, true, Reason::StoppedBeforeFull, 0);
  f.sample(40);
  expect(f, true, false, Reason::None);
  for (int i = 0; i < 3; ++i) {
    f.observe(39);
    f.hold(40, 60000);
  }
  expect(f, true, false, Reason::None);
}

static void earliest_deadline_wins_and_interruption_breaks_a_tie() {
  for (int stop : {100, 110}) {
    CycleFake f;
    interrupt_at(f, stop * 1000);
    const auto wait = stop == 100 ? Reason::StoppedBeforeFull : Reason::AwaitingStart;
    const auto cause = stop == 100 ? Reason::StoppedBeforeFull : Reason::FailedToStart;
    expect(f, true, false, wait, 120 - stop);
    f.hold(7, (120 - stop) * 1000 - 50);
    expect(f, true, false, wait, 1);
    f.sample(7);
    expect(f, true, true, cause, 0);
    f.hold(7, 9950);
    f.start();  // At 130 s even the later deadline has been reached.
    assert(f.result().state == State::Starting);
    expect(f, true, true, cause, 0);
    f.hold(38, 3150);
    f.sample(15);
    expect(f, true, true, cause, 0);
  }
}

static void a_fault_above_start_waits_for_low_and_a_second_collapse_cannot_restart_grace() {
  CycleFake f;
  clear_baseline(f);
  f.sample(0, 50, 65);
  f.start();
  f.engage();
  expect(f, false, false, Reason::None);
  f.hold(35, 2000);
  f.sample(50);
  f.sample(51);
  assert(f.result().state == State::Fault);
  f.hold(16, 2000);
  expect(f, false, false, Reason::None);
  f.sample(15);
  expect(f, true, false, Reason::StoppedBeforeFull, 20);
  f.hold(7, 9950);
  f.start();
  assert(f.diag.attempt() == 2);
  f.hold(38, 3150);
  f.sample(15);
  expect(f, true, false, Reason::StoppedBeforeFull, 7);
  f.hold(7, 6800);
  expect(f, true, true, Reason::StoppedBeforeFull, 0);
}

static void recovery_or_completion_at_expiry_wins_and_late_completion_clears_the_alarm() {
  enum Case { Recovery, Completion, LateCompletion };
  for (auto test : {Recovery, Completion, LateCompletion}) {
    CycleFake f;
    clear_baseline(f);
    f.sample(0, 50, 40);
    f.hold(0, 60000);
    f.observe(40);
    f.hold(0, test == LateCompletion ? 49950 : 44950);
    f.start();
    f.engage();
    if (test != Recovery) f.observe(97);
    f.hold(40, test == LateCompletion ? 4950 : 9950);
    expect(f, true, false, Reason::AwaitingStart, 1);
    if (test == Recovery) {
      f.sample(40);
      expect(f, true, false, Reason::None);
      continue;
    }
    if (test == LateCompletion) {
      f.sample(40);
      expect(f, true, true, Reason::FailedToStart, 0);
      f.hold(40, 950);
    }
    f.sample(60, 50, 97);
    assert(f.result().outcome == Outcome::Completed);
    expect(f, false, false, Reason::None);
    if (test == Completion) {
      f.hold(25, 9950);
      f.sample(38);
      f.sample(53);
      assert(f.result().state == State::Flushing);
    }
    f.sample(15);
    expect(f, false, false, Reason::None);
  }
}

static void only_a_supported_short_stop_at_65_gallons_arms_interruption_on_decay() {
  for (bool supported : {true, false}) {
    CycleFake f;
    clear_baseline(f);
    f.sample(0, 50, 65);
    f.start();
    f.engage();
    f.hold(40, 9950);
    expect(f, false, false, Reason::None);
    f.sample(40);
    expect(f, true, false, Reason::None);
    f.observe(65);
    f.hold(40, 5950);
    f.sample(60, 50, supported ? 65 : 97);
    assert(f.result().outcome == (supported ? Outcome::Interrupted : Outcome::Unknown));
    f.hold(25, 3000);
    assert(std::isnan(f.watch.result().remaining_s));
    f.sample(15);
    if (supported) expect(f, true, false, Reason::StoppedBeforeFull, 20);
    else assert(std::isnan(f.watch.result().remaining_s));
  }
}

static void a_lone_high_endpoint_cannot_silence_the_next_low_water_watch() {
  for (bool high_idle : {false, true}) {
    CycleFake f;
    clear_baseline(f);
    f.sample(0, 50, 40);
    f.start();
    f.engage();
    f.run();
    expect(f, true, false, Reason::None);

    // Fill at 3 gal/min. The final 96.70, 96.85, 97.00 gal reports
    // support neither completion nor an interruption at shutdown.
    for (int i = 5; i < 380; ++i) {
      f.observe(40 + 0.15 * i);
      f.hold(40, i == 379 ? 2950 : 3000);
    }
    f.sample(60, 50, 97);
    const auto stop = f.now;
    assert(f.result().endpoint_ms == stop && f.result().outcome == Outcome::Unknown);
    f.hold(25, 3000);
    f.sample(15);
    f.idle();
    expect(f, true, false, Reason::None);
    if (high_idle) {
      f.observe(97);
      f.hold(0, 60000);
      f.observe(97);
    }
    assert(f.result().high_idle == high_idle);
    expect(f, true, false, Reason::None);

    // The outstanding request has no deadline until the new draw reaches
    // 40 gal. Repeated low readings must not move that deadline.
    for (int tenths = 969; tenths >= 400; --tenths) {
      f.hold(0, 1000);
      f.observe(tenths / 10.0);
      if (tenths > 400) expect(f, true, false, Reason::None);
    }
    expect(f, true, false, Reason::AwaitingStart, 120);
    f.hold(0, 10000);
    f.observe(39);
    f.hold(0, 50000);
    f.observe(39);
    f.hold(0, 59000);
    expect(f, true, false, Reason::AwaitingStart, 1);
    f.hold(0, 1000);
    expect(f, true, true, Reason::FailedToStart, 0);
    f.observe(39);
    f.hold(0, 60000);
    expect(f, true, true, Reason::FailedToStart, 0);
    assert(f.result().endpoint_ms == stop && f.result().outcome == Outcome::Unknown);
  }
}

int main() {
  cold_idle_needs_two_fresh_highs_before_a_partial_draw_is_known_clear();
  crossing_again_and_client_absence_cannot_extend_a_pending_start();
  a_retry_at_45_s_clears_the_50_s_alarm_only_at_60_s();
  earliest_deadline_wins_and_interruption_breaks_a_tie();
  a_fault_above_start_waits_for_low_and_a_second_collapse_cannot_restart_grace();
  recovery_or_completion_at_expiry_wins_and_late_completion_clears_the_alarm();
  only_a_supported_short_stop_at_65_gallons_arms_interruption_on_decay();
  a_lone_high_endpoint_cannot_silence_the_next_low_water_watch();
  std::puts("Refill request and deadline scenarios passed");
}
