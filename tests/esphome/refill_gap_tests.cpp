#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using Reason = water_monitor::RefillReason;
using Outcome = water_monitor::RefillOutcome;

static void expect(const CycleFake &f, Reason reason, double seconds = NAN, bool live = true) {
  const auto &r = f.watch.result();
  assert(f.watch.live() == live && r.requested == true && r.reason == reason);
  if (reason == Reason::Unknown) assert(!r.overdue);
  else assert(r.overdue == (seconds == 0));
  assert(std::isnan(seconds) ? std::isnan(r.remaining_s) : r.remaining_s == seconds);
}

static void begin_watch(CycleFake &f) {
  f.idle();
  f.observe(39);
  expect(f, Reason::AwaitingStart, 120);
}

// A power cycle creates fresh sampler, cycle, and watch objects with the
// same configuration. The previous monitor's uptime has no meaning here.
static void reboot_at_low_water() {
  CycleFake boot;
  boot.idle();
  const auto &r = boot.watch.result();
  assert(!boot.watch.live() && !r.requested && !r.overdue);
  assert(r.reason == Reason::Unknown && std::isnan(r.remaining_s));
  assert(boot.diag.attempt() == 0 && !boot.result().endpoint_ms);
  boot.observe(39);
  expect(boot, Reason::AwaitingStart, 120);
  boot.hold(0, 119000);
  expect(boot, Reason::AwaitingStart, 1);
  boot.hold(0, 1000);
  expect(boot, Reason::FailedToStart, 0);
}

static void a_sensor_gap_alone_pauses_the_watch_at_45_seconds() {
  enum Case { Client, Level, Pressure, Reboot };
  for (auto test : {Client, Level, Pressure, Reboot}) {
    CycleFake f;
    begin_watch(f);
    f.hold(0, 45000);
    expect(f, Reason::AwaitingStart, 75);
    if (test == Reboot) {
      reboot_at_low_water();
      continue;
    }
    if (test != Client) {
      if (test == Pressure) f.sample(NAN);
      else f.observe(NAN);
      f.hold(test == Pressure ? NAN : 0, 90000);
      expect(f, Reason::Unknown, NAN, false);
      if (test == Pressure) f.idle();
      else f.observe(39);
      expect(f, Reason::AwaitingStart, 75);
    }
    // No client reads during these 74 seconds of healthy local sampling.
    f.hold(0, 74000);
    expect(f, Reason::AwaitingStart, 1);
    f.hold(0, 1000);
    expect(f, Reason::FailedToStart, 0);
  }
}

static void collapse(CycleFake &f) {
  f.start();
  f.hold(38, 3150);
  f.sample(15);
  assert(f.result().outcome == Outcome::Interrupted);
}

static void a_new_interruption_shortens_the_wait_and_seven_seconds_survive_a_gap() {
  CycleFake f;
  begin_watch(f);
  f.hold(0, 45000);
  f.observe(NAN);
  f.hold(0, 90000);
  f.observe(65);
  expect(f, Reason::AwaitingStart, 75);
  collapse(f);
  expect(f, Reason::StoppedBeforeFull, 20);
  f.hold(7, 13000);
  expect(f, Reason::StoppedBeforeFull, 7);
  reboot_at_low_water();  // A different boot cannot inherit that remainder.
  f.sample(NAN);
  f.hold(NAN, 30000);
  expect(f, Reason::Unknown, NAN, false);
  f.idle();
  expect(f, Reason::StoppedBeforeFull, 7);
  f.hold(0, 6950);
  expect(f, Reason::StoppedBeforeFull, 1);
  f.sample(0);
  expect(f, Reason::StoppedBeforeFull, 0);
  f.observe(NAN);
  expect(f, Reason::StoppedBeforeFull, 0, false);
}

static void retries_and_lost_inputs_preserve_the_original_alarm_until_recovery() {
  CycleFake f;
  begin_watch(f);
  f.hold(0, 120000);
  expect(f, Reason::FailedToStart, 0);
  collapse(f);
  expect(f, Reason::FailedToStart, 0);
  f.observe(NAN);
  f.hold(7, 20000);
  expect(f, Reason::FailedToStart, 0, false);
  f.observe(97);
  expect(f, Reason::FailedToStart, 0);
  reboot_at_low_water();
  f.start();
  assert(f.diag.attempt() == 2);
  f.engage();
  f.hold(40, 9950);
  expect(f, Reason::FailedToStart, 0);
  f.sample(40);
  expect(f, Reason::None);
}

static void filling(CycleFake &f) {
  f.idle();
  f.observe(65);
  f.start();
  f.engage();
  f.run();
  expect(f, Reason::None);
}

static void an_unobserved_stop_above_start_gets_a_fresh_normal_watch() {
  for (bool pressure : {false, true}) {
    CycleFake f;
    filling(f);
    f.observe(97);
    if (pressure) f.sample(NAN);
    else f.observe(NAN);
    f.hold(pressure ? NAN : 0, 30000);
    expect(f, Reason::Unknown, NAN, false);
    if (pressure) f.idle();
    else f.observe(97);
    assert(f.cycle.off() && f.result().outcome == Outcome::Unknown);
    expect(f, Reason::AwaitingStart, 120);
    // Even a fresh idle baseline cannot replace the missing endpoint.
    f.sample(0, 50, 97);
    f.hold(0, 6000);
    f.observe(97);
    assert(f.result().high_idle);
    expect(f, Reason::AwaitingStart, 114);
  }
}

static void interruption_requires_the_stop_and_low_to_be_on_the_same_side_of_the_gap() {
  for (bool gap_before_stop : {false, true}) {
    CycleFake f;
    filling(f);
    if (gap_before_stop) {
      // A pre-gap high pair cannot turn the subsequent short stop into success.
      f.observe(97);
      f.hold(40, 6000);
      f.observe(97);
      f.sample(40, 50, NAN);
      f.hold(40, 10000);
    }
    f.observe(65);
    f.hold(40, 5950);
    f.sample(60, 50, 65);
    assert(f.result().outcome == Outcome::Interrupted);
    if (!gap_before_stop) f.observe(NAN);
    f.hold(25, 3000);
    f.observe(65);
    assert(std::isnan(f.watch.result().remaining_s));
    f.sample(15);
    if (gap_before_stop) expect(f, Reason::StoppedBeforeFull, 20);
    else expect(f, Reason::AwaitingStart, 120);
  }
}

int main() {
  a_sensor_gap_alone_pauses_the_watch_at_45_seconds();
  a_new_interruption_shortens_the_wait_and_seven_seconds_survive_a_gap();
  retries_and_lost_inputs_preserve_the_original_alarm_until_recovery();
  an_unobserved_stop_above_start_gets_a_fresh_normal_watch();
  interruption_requires_the_stop_and_low_to_be_on_the_same_side_of_the_gap();
  std::puts("Refill gap scenarios passed");
}
