#include "refill_cycle_fake.h"
#include "water_demand.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

static void edit(CalibrationNumber &field, float value) {
  TemplateNumberFake number{static_cast<float>(field.value())};
  number.request(value, [&](float x) { assert(field.edit(number, x)); });
  assert(number.state == value && number.saved == value);
}

static void settings_restore_valid_steps_and_reject_invalid_edits_before_saving() {
  RefillWatch watch, reboot;
  auto check = [](CalibrationNumber &field, CalibrationNumber &restored, float initial,
                  float low, float high, float off_step, float saved) {
    TemplateNumberFake number{off_step};
    field.restore(number);
    assert(field.value() == initial && number.state == initial);
    auto request = [&](float value) {
      number.request(value, [&](float x) { field.edit(number, x); });
    };
    for (float value : {high, low, saved}) {
      request(value);
      assert(number.saved == value && number.state == value);
    }
    for (float value : {low - 1, high + 1, off_step, NAN, INFINITY}) {
      request(value);
      assert(number.saved == saved && number.state == saved);
    }
    number.setup();
    restored.restore(number);
    assert(restored.value() == field.value() && static_cast<float>(restored.value()) == saved);
  };
  check(watch.start, reboot.start, 0, 0, 10000, 40.05f, 40.1f);
  check(watch.start_grace, reboot.start_grace, 120, 1, 3600, 5.5f, 90);
  check(watch.interruption_grace, reboot.interruption_grace, 20, 1, 3600, 3.5f, 15);
}

static void unresolved(const CycleFake &f) {
  const auto &r = f.watch.result();
  assert(!r.requested && !r.overdue && r.reason == RefillReason::Unknown);
  assert(std::isnan(r.remaining_s) && f.watch.progress() == RefillProgress::Unverified);
}

static void clear(const CycleFake &f) {
  const auto &r = f.watch.result();
  assert(r.requested == false && r.overdue == false && r.reason == RefillReason::None);
  assert(std::isnan(r.remaining_s) && f.watch.progress() == RefillProgress::Clear);
}

static void a_start_edit_waits_for_a_report_and_cannot_retime_a_request() {
  CycleFake f;
  f.idle();
  f.observe(65);
  f.hold(0, 6000);
  unresolved(f);
  f.observe(97);
  f.hold(0, 3000);
  f.observe(97);
  f.hold(0, 3000);
  unresolved(f);  // Six seconds have passed, but only the pressure was refreshed.
  f.observe(97);
  clear(f);
  assert(!f.result().endpoint_ms && f.result().outcome == RefillOutcome::Unknown);
  f.hold(0, 3000);
  f.observe(40.1);
  clear(f);
  edit(f.watch.start, 40.1f);
  edit(f.watch.start_grace, 8);
  f.hold(0, 3000);
  clear(f);
  f.observe(40.1);
  const auto &r = f.watch.result();
  assert(r.requested == true && r.overdue == false && r.reason == RefillReason::AwaitingStart);
  assert(r.remaining_s == 8);
  edit(f.watch.start, 39.9f);
  edit(f.watch.start_grace, 3600);
  f.hold(0, 3000);
  f.observe(40.2);
  assert(r.remaining_s == 5 && r.requested == true);
  f.hold(0, 5000);
  assert(r.overdue == true && r.reason == RefillReason::FailedToStart && r.remaining_s == 0);
  edit(f.watch.start, 0);
  f.observe(98);
  edit(f.watch.start, 40);
  f.hold(0, 6000);
  f.observe(98);
  assert(r.requested == true && r.overdue == true && r.reason == RefillReason::FailedToStart);
}

static void interruption_grace_is_captured_at_the_low_return() {
  CycleFake f;
  f.idle();
  f.observe(65);
  f.start();
  f.hold(38, 3150);
  edit(f.watch.interruption_grace, 7);
  f.sample(15);
  const auto &r = f.watch.result();
  assert(r.requested == true && r.overdue == false && r.remaining_s == 7);
  assert(f.watch.progress() == RefillProgress::InterruptionGrace);
  edit(f.watch.interruption_grace, 1);
  f.hold(7, 6000);
  assert(r.remaining_s == 1 && r.overdue == false);
  f.hold(7, 1000);
  assert(r.overdue == true && r.reason == RefillReason::StoppedBeforeFull);
}

static void an_unset_or_overlapping_start_cannot_establish_supervision() {
  for (float start : {0.f, 97.f, 97.1f}) {
    CycleFake f;
    edit(f.watch.start, start);
    f.idle();
    f.observe(97);
    f.hold(0, 6000);
    f.observe(97);
    unresolved(f);
    f.hold(0, 3000);
    f.observe(0);
    unresolved(f);
  }
}

static void an_attempt_keeps_its_full_settings_through_the_endpoint() {
  for (bool full : {true, false}) {
    CycleFake f;
    f.idle();
    f.observe(65);
    f.start();
    // Either edit makes the next threshold equal to S.
    if (full) edit(f.cycle.full, 43);
    else edit(f.cycle.tolerance, 60);
    f.hold(38, 1000);
    f.observe(40);
    assert(f.watch.result().remaining_s == 120);
    f.hold(38, 3950);
    f.sample(28);
    f.run();
    f.observe(97);
    f.hold(40, 5950);
    f.sample(60, 50, 97);
    assert(f.result().outcome == RefillOutcome::Completed);
    clear(f);
    f.sample(15);
    unresolved(f);
  }
}

static void a_pressure_gap_does_not_apply_edits_until_the_next_attempt() {
  for (bool during : {false, true}) {
    for (bool direct : {false, true}) {
      CycleFake f;
      f.idle();
      f.observe(94);
      f.start();
      f.engage();
      f.run();
      auto edit_for_retry = [&] {
        if (direct) edit(f.cycle.tolerance, 5);
        else edit(f.cycle.full, 98);
        f.pressure.settings().shutdown_threshold = 65;
        f.pressure.settings().idle = 10;
      };
      if (!during) edit_for_retry();
      f.sample(NAN);
      for (int i = 0; i <= 10; ++i) {
        f.hold(40, 3000);
        f.observe(94.5 + 0.15 * i);
        if (during && i == 3) edit_for_retry();
        // The edit cannot restart the 21 s of fresh level evidence.
        if (i == 7) assert(f.result().recovered && f.result().state == OperatingState::Running);
      }
      assert(f.diag.attempt() == 1 && f.cycle.high_gallons() == 97);
      assert(f.cycle.attempt_full() == 100 && f.cycle.attempt_tolerance() == 3);
      if (!direct) {
        f.sample(60, 50, 96);
        assert(f.result().endpoint_ms == f.now && f.result().outcome == RefillOutcome::Interrupted);
      }
      f.sample(15);
      const auto &watch = f.watch.result();
      assert(f.result().outcome == RefillOutcome::Interrupted && watch.remaining_s == 20);
      f.hold(7, 20000);
      assert(watch.overdue == true && watch.reason == RefillReason::StoppedBeforeFull);

      f.start();
      assert(f.diag.attempt() == 2 && f.cycle.high_gallons() == 95);
      f.engage();
      f.run();
      f.observe(96);
      f.hold(40, 5950);
      f.sample(60, 50, 96);
      assert(!f.result().endpoint_ms && f.result().state == OperatingState::Running);
      f.sample(65);
      assert(f.result().endpoint_ms == f.now && f.result().outcome == RefillOutcome::Completed);
      f.sample(15);
      assert(f.result().state == OperatingState::WaitingForFlush);
      f.sample(10);
      assert(f.result().state == OperatingState::Idle);
      clear(f);
    }
  }
}

static void an_endpoint_without_valid_supervision_cannot_clear_a_latched_alarm() {
  CycleFake f;
  edit(f.watch.start_grace, 1);
  f.idle();
  f.observe(40);
  f.hold(0, 1000);
  const auto &r = f.watch.result();
  assert(r.overdue == true);
  edit(f.watch.start, 97);
  f.hold(0, 2000);
  f.observe(41);
  f.start();
  f.engage();
  f.run();
  f.observe(97);
  f.hold(40, 5950);
  f.sample(60, 50, 97);
  assert(f.result().outcome == RefillOutcome::Completed && r.overdue == true);
  edit(f.watch.start, 40);
  f.sample(15, 50, 97);
  assert(r.requested == true && r.overdue == true && r.reason == RefillReason::FailedToStart);
}

static void calibration_edits_cannot_reuse_high_evidence_or_arm_from_an_old_distance() {
  CycleFake f;
  TankVolume tank;
  TemplateNumberFake empty{2000}, scale{2.54f};
  tank.restore(empty, scale);
  auto report = [&] {
    tank.observe(1, f.now, false);
    f.level = tank.level();
    f.update();
  };
  auto recalibrate = [&](float mm) {
    empty.request(mm, [&](float x) { assert(tank.edit(empty, TankVolume::Setting::EmptyMm, x)); });
    f.level = tank.level();
    f.update();
  };
  f.idle();
  report();
  f.hold(0, 3000);
  recalibrate(1990);
  f.hold(0, 3000);
  report();
  unresolved(f);
  f.hold(0, 6000);
  report();
  clear(f);
  f.hold(0, 3000);
  recalibrate(1399);
  unresolved(f);
  f.hold(0, 3000);
  report();
  assert(f.watch.result().requested == true && f.watch.result().remaining_s == 120);
}

static void verified_idle_allows_quiet_zero_and_measured_draw_through_a_request() {
  CycleFake f;
  WaterDemand demand;
  auto poll = [&] {
    demand.poll(f.now, f.level, f.diag.rate_phase(f.now), f.diag.attempt(),
                f.diag.last_sample_ms(), f.watch.progress());
  };
  auto wait = [&](int seconds) {
    while (seconds--) {
      f.hold(0, 1000);
      poll();
    }
  };
  f.idle();
  f.observe(97);
  poll();
  wait(121);
  assert(std::isnan(demand.result().gpm));
  f.observe(97);
  poll();
  assert(demand.rates().result().method == RateMethod::QuietIdle);
  assert(demand.result().gpm == 0 && demand.result().production_assumed == false);
  for (double gallons : {40.3, 40.15, 40.0}) {
    wait(10);
    f.observe(gallons);
    poll();
  }
  assert(f.watch.progress() == RefillProgress::Pending);
  assert(demand.result().gpm == 0.9 && demand.result().production_assumed == false);
}

int main() {
  settings_restore_valid_steps_and_reject_invalid_edits_before_saving();
  a_start_edit_waits_for_a_report_and_cannot_retime_a_request();
  interruption_grace_is_captured_at_the_low_return();
  an_unset_or_overlapping_start_cannot_establish_supervision();
  an_attempt_keeps_its_full_settings_through_the_endpoint();
  a_pressure_gap_does_not_apply_edits_until_the_next_attempt();
  an_endpoint_without_valid_supervision_cannot_clear_a_latched_alarm();
  calibration_edits_cannot_reuse_high_evidence_or_arm_from_an_old_distance();
  verified_idle_allows_quiet_zero_and_measured_draw_through_a_request();
  std::puts("Refill settings scenarios passed");
}
