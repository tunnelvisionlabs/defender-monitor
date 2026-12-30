#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

struct Stop {
  double gallons;
  RefillOutcome outcome;
};

// With a 97 gal boundary, only the first series has two high observations
// at least six seconds apart. The second reaches full just once.
static constexpr Stop stops[] = {{97.35, RefillOutcome::Completed},
                                 {97.00, RefillOutcome::Unknown},
                                 {96.85, RefillOutcome::Interrupted}};

static void witnessed_fill(CycleFake &f) {
  f.idle();
  f.observe(95.5);
  f.start();
  f.engage();
  f.run();
}

// The next report is the first that can prove 20 s of renewed filling.
static void approach_stop(CycleFake &f, double last) {
  for (int i = 7; i > 0; --i) {
    f.hold(40, 3000);
    f.observe(last - 0.15 * i);
  }
  f.hold(40, 3000);
  assert(!f.result().recovered);
}

static void check_low_return(CycleFake &f, Stop stop, int minutes) {
  const auto &watch = f.watch.result();
  assert(f.cycle.off() && f.result().outcome == stop.outcome);
  assert(watch.requested == (stop.outcome != RefillOutcome::Completed));
  assert(watch.overdue == false);
  if (stop.outcome == RefillOutcome::Interrupted) {
    assert(watch.remaining_s == 20 && watch.reason == RefillReason::StoppedBeforeFull);
  } else {
    assert(std::isnan(watch.remaining_s) && watch.reason == RefillReason::None);
  }
  for (int i = 0; i < minutes; ++i) {
    f.hold(7, 60000);
    f.observe(stop.gallons);
    assert(watch.requested == (stop.outcome != RefillOutcome::Completed));
    assert(watch.overdue == (stop.outcome == RefillOutcome::Interrupted));
    if (stop.outcome == RefillOutcome::Interrupted)
      assert(watch.reason == RefillReason::StoppedBeforeFull && watch.remaining_s == 0);
    else
      assert(watch.reason == RefillReason::None && std::isnan(watch.remaining_s));
  }
}

static void renewed_filling_at_shutdown_keeps_the_witnessed_stop_rules() {
  for (auto stop : stops) {
    for (int offset : {-50, -1, 0}) {
      CycleFake f;
      witnessed_fill(f);
      f.sample(NAN);
      approach_stop(f, stop.gallons);
      if (offset == -50) {
        f.sample(49, 50, stop.gallons);
        f.sample(56);
      } else {
        f.sample(49);
        f.sample(56, 50, stop.gallons, offset);
      }
      assert(f.diag.phase() == PressureDiagnostics::Phase::Pause);
      assert(f.result().recovered && f.result().endpoint_ms == f.now);
      assert(f.result().state != OperatingState::Running && f.result().outcome == stop.outcome);
      f.hold(25, 3000);
      f.sample(7);
      check_low_return(f, stop, 2);
      if (stop.outcome == RefillOutcome::Unknown) {
        f.sample(7, 50, 40);
        assert(f.watch.result().reason == RefillReason::AwaitingStart);
        assert(f.watch.result().remaining_s == 120);
      }
    }
  }
}

static void a_late_level_or_a_new_gap_still_requires_normal_grace() {
  for (bool late : {false, true}) {
    CycleFake f;
    witnessed_fill(f);
    f.sample(NAN);
    const double last = late ? 97.35 : 96.85;
    approach_stop(f, last);
    f.sample(49);
    f.sample(56, 50, last, late ? 1 : 0);
    if (late) {
      assert(!f.result().recovered && !f.result().endpoint_ms);
    } else {
      assert(f.result().recovered && f.result().outcome == RefillOutcome::Interrupted);
      // Support breaks before the next conversion. The previous endpoint
      // must not cancel this new fallback or supply the short grace.
      ++f.level.series;
      f.observe(last, 1);
    }
    f.hold(25, 3000);
    f.sample(7);
    assert(f.watch.result().reason == RefillReason::AwaitingStart);
    assert(f.watch.result().remaining_s == 120);
  }
}

enum Prior { PendingStart, FailedStart, PendingStop, FailedStop };

static void retry_after_gap(CycleFake &f, Prior prior, double last) {
  const bool start_watch = prior == PendingStart || prior == FailedStart;
  const bool expired = prior == FailedStart || prior == FailedStop;
  f.idle();
  if (start_watch) {
    TemplateNumberFake start{96};
    f.watch.start.restore(start);
    f.observe(95.5);
    if (expired) f.hold(0, 120000);
  } else {
    // Keep the first interruption pending through the retry. A second
    // interruption would use the restored 20 s grace at its low return.
    TemplateNumberFake grace{60}, normal{20};
    if (!expired) f.watch.interruption_grace.restore(grace);
    f.observe(95.5);
    f.start();
    f.hold(38, 3150);
    f.sample(15);
    f.hold(7, 30000);
    if (!expired) f.watch.interruption_grace.restore(normal);
  }
  f.start();
  f.engage();
  f.hold(40, 9950);  // Just short of 15 s of supported recovery.
  const auto &watch = f.watch.result();
  assert(watch.requested == true && watch.overdue == expired);
  assert(watch.remaining_s == (expired ? 0 : start_watch ? 105 : 15));
  assert(watch.reason == (!start_watch ? RefillReason::StoppedBeforeFull :
                          expired ? RefillReason::FailedToStart : RefillReason::AwaitingStart));
  f.sample(NAN);
  approach_stop(f, last);
}

static void earlier_recovery_clears_the_old_watch_before_the_new_stop() {
  for (auto prior : {PendingStart, FailedStart, PendingStop, FailedStop}) {
    for (int psi : {56, 7, 18}) {
      for (auto stop : stops) {
        for (bool together : {false, true}) {
          CycleFake f;
          retry_after_gap(f, prior, stop.gallons);
          f.sample(psi == 56 ? 49 : 40);
          if (together) {
            f.sample(psi, 50, stop.gallons, -1);
          } else {
            f.observe(stop.gallons, 49);
            f.sample(psi, 1);
          }
          if (psi == 18) f.sample(7);
          assert(f.result().recovered && f.result().endpoint_ms == f.now);
          assert(f.result().outcome == stop.outcome);
          if (psi == 56) {
            assert(f.watch.result().overdue == false && std::isnan(f.watch.result().remaining_s));
            f.hold(25, 3000);
            f.sample(7);
          }
          check_low_return(f, stop, 0);
        }
      }
    }
  }
}

enum Schedule { Together, RadarFirst, PressureFirst };

static void tied_readings(CycleFake &f, int psi, double gallons, Schedule schedule) {
  if (schedule == RadarFirst) {
    f.observe(gallons, 50);
    f.sample(psi, 0);
  } else if (schedule == PressureFirst) {
    f.sample(psi);
    f.observe(gallons);
  } else {
    f.sample(psi, 50, gallons);
  }
}

static void an_ambiguous_endpoint_alone_cannot_cancel_an_earlier_deadline_or_alarm() {
  for (auto prior : {PendingStart, FailedStart, PendingStop, FailedStop}) {
    for (auto schedule : {Together, RadarFirst, PressureFirst}) {
      CycleFake f;
      retry_after_gap(f, prior, 97);
      f.sample(49);
      tied_readings(f, 56, 97, schedule);
      assert(f.result().recovered && f.result().outcome == RefillOutcome::Unknown);
      assert(f.result().endpoint_ms == f.now);
      f.hold(25, 3000);
      f.sample(7);
      const auto &watch = f.watch.result();
      assert(watch.requested == true && watch.overdue == (prior == FailedStart || prior == FailedStop));
      assert(watch.remaining_s == (prior == PendingStart ? 102 : prior == PendingStop ? 12 : 0));
      assert(watch.reason == (prior == PendingStart ? RefillReason::AwaitingStart :
                              prior == FailedStart ? RefillReason::FailedToStart :
                              RefillReason::StoppedBeforeFull));
    }
  }
}

static void a_surge_cannot_arm_from_a_low_replaced_in_the_same_millisecond() {
  for (auto schedule : {Together, RadarFirst, PressureFirst}) {
    CycleFake f;
    TemplateNumberFake start{96.9f};
    f.watch.start.restore(start);
    witnessed_fill(f);
    f.sample(NAN);
    approach_stop(f, 97);
    f.sample(49);
    // The cached 96.85 gal is below start. Only the tied 97 gal report
    // should govern this new watch, even when pressure arrives first.
    tied_readings(f, 56, 97, schedule);
    assert(f.result().recovered && f.result().outcome == RefillOutcome::Unknown);
    f.hold(25, 3000);
    f.sample(7);
    check_low_return(f, {97, RefillOutcome::Unknown}, 2);
  }

  // Without a replacement the supported low still needs a deadline.
  CycleFake f;
  witnessed_fill(f);
  f.sample(NAN);
  approach_stop(f, 39.8);
  f.sample(49);
  f.sample(56);
  ++f.now;
  f.update();
  assert(f.watch.result().reason == RefillReason::AwaitingStart);
  assert(f.watch.result().remaining_s == 120);
}

static void approach_drop(CycleFake &f, Stop stop, bool at_boot) {
  if (at_boot) {
    f.sample(40);
  } else {
    witnessed_fill(f);
    f.sample(NAN);
  }
  approach_stop(f, stop.gallons);
  f.sample(40);
}

static void a_tied_report_can_confirm_a_surge_but_cannot_precede_a_drop() {
  for (auto schedule : {Together, RadarFirst, PressureFirst}) {
    for (auto stop : stops) {
      for (int psi : {56, 7, 18}) {
        for (bool boot : {true, false}) {
          CycleFake f;
          approach_drop(f, stop, boot);
          tied_readings(f, psi, stop.gallons, schedule);
          if (psi == 56) {
            assert(f.result().recovered && f.result().endpoint_ms == f.now);
            f.hold(25, 3000);
            f.sample(7);
            check_low_return(f, stop, 0);
          } else {
            if (psi == 18) f.sample(7);
            assert(!f.result().recovered && !f.result().endpoint_ms);
          }
        }
      }
    }
  }
}

static void a_supported_level_can_prove_recovery_between_conversions() {
  CycleFake f;
  retry_after_gap(f, FailedStop, 97);
  f.observe(97, 20);
  f.update();  // Still the same millisecond. A pressure tie is possible.
  assert(f.watch.result().overdue == true);
  ++f.now;
  f.update();
  assert(f.result().recovered && f.result().outcome == RefillOutcome::InProgress);
  assert(f.watch.result().overdue == false && f.watch.result().requested == true);
}

static void check_retry(CycleFake &f, bool at_boot) {
  // Residual pressure must allow a real retry even without a startup at boot.
  assert(f.diag.attempt() == (at_boot ? 0u : 1u));
  f.start();
  f.engage();
  f.run();
  assert(f.diag.attempt() == (at_boot ? 1u : 2u) && f.result().sustained);
  assert(f.watch.result().requested == true && f.watch.result().overdue == false);
}

static void direct_return(Stop stop, bool at_boot, int first_psi, bool together) {
  CycleFake f;
  approach_drop(f, stop, at_boot);
  // The level always arrives 1 ms before pressure falls. Only the
  // scheduling of the monitor pass changes between these two paths.
  if (together) {
    f.sample(first_psi, 50, stop.gallons, -1);
  } else {
    f.observe(stop.gallons, 49);
    f.sample(first_psi, 1);
  }
  if (first_psi == 18) {
    // Leaving the radar's high-pressure mode is not yet an idle return.
    assert(f.result().recovered && f.result().state == OperatingState::Running);
    assert(!f.result().endpoint_ms && !f.cycle.off());
    f.sample(7);
  }
  assert(f.result().recovered && f.result().endpoint_ms == f.now);
  check_low_return(f, stop, 3);
  check_retry(f, at_boot);
}

static void only_levels_strictly_before_the_drop_can_prove_filling() {
  for (bool boot : {true, false}) {
    for (int psi : {7, 18}) {
      // Sweep every ms since the previous conversion, through the first
      // report after the drop. None of these cases involves a surge.
      for (int offset = -49; offset <= 1; ++offset) {
        for (auto stop : stops) {
          CycleFake f;
          approach_drop(f, stop, boot);
          f.sample(psi, 50, stop.gallons, offset);
          if (psi == 18) f.sample(7);
          if (offset >= 0) {
            assert(!f.result().recovered && !f.result().endpoint_ms);
            continue;
          }
          assert(f.result().recovered && f.result().endpoint_ms == f.now);
          check_low_return(f, stop, 0);
          f.hold(7, 4000);
          check_retry(f, boot);
        }
      }
    }
  }
}

static void a_level_before_a_pressure_drop_preserves_the_stop_and_next_retry() {
  for (int psi : {7, 18}) {
    for (bool together : {false, true}) {
      for (auto stop : stops) direct_return(stop, false, psi, together);
      direct_return({39.8, RefillOutcome::Interrupted}, true, psi, together);
      // Without a witnessed start an ambiguous stop may be the first
      // time the watch sees the request, even above the start volume.
      direct_return({97, RefillOutcome::Unknown}, true, psi, together);
    }
  }
}

static void a_level_without_continuous_high_pressure_cannot_establish_a_boot_fill() {
  enum Case { Tied, Later, PressureGap, Invalid, NewSeries };
  for (auto test : {Tied, Later, PressureGap, Invalid, NewSeries}) {
    CycleFake f;
    f.sample(40);
    approach_stop(f, 39.8);
    f.sample(40);
    if (test == NewSeries) ++f.level.series;
    f.sample(test == Invalid ? NAN : 7, test == PressureGap ? 151 : 50,
             39.8, test == Tied ? 0 : test == Later ? 1 : -1);
    f.hold(7, 3000);
    assert(!f.result().recovered && !f.result().endpoint_ms && !f.watch.live());
    f.start();
    assert(f.diag.attempt() == 0);
  }
}

static void a_boot_fill_freezes_the_first_supported_surge_before_a_long_flush() {
  enum Timing { Separate, Together, Tied, PressureFirst };
  for (int age_ms : {50, 100, 1000, 1050}) {
    for (auto timing : {Separate, Together, Tied, PressureFirst}) {
      CycleFake f;
      f.sample(40);
      approach_stop(f, 97.35);
      // Only 40 psi can support the 10 psi rise to 56. The final level
      // first establishes filling 1 ms before the surge or exactly at it.
      if (age_ms == 50) f.sample(40);
      else f.hold(49, age_ms - 50);
      if (timing == Separate) {
        f.observe(97.35, 49);
        f.sample(56, 1);
      } else if (timing == PressureFirst) {
        f.sample(56);
        f.observe(97.35);
      } else {
        f.sample(56, 50, 97.35, timing == Tied ? 0 : -1);
      }
      assert(f.result().recovered && f.diag.attempt() == 0);
      if (age_ms > 1000) {
        assert(f.result().state == OperatingState::Running && !f.result().endpoint_ms);
        continue;
      }
      const auto stop = f.now;
      assert(f.result().state == OperatingState::WaitingForFlush && f.result().endpoint_ms == stop);
      assert(f.result().outcome == RefillOutcome::Completed);
      f.hold(25, 9950);
      f.sample(38);
      f.hold(46, 1000);
      assert(f.result().state == OperatingState::Flushing);
      // Flush withdrawals outlive the 90 s high evidence. They cannot
      // turn the witnessed completion into an interruption alarm.
      for (int i = 1; i <= 34; ++i) {
        f.hold(46, 3000);
        f.observe(97.35 - 0.06 * i);
      }
      f.sample(7);
      f.hold(7, 21000);
      assert(f.cycle.off() && f.result().endpoint_ms == stop);
      assert(f.result().outcome == RefillOutcome::Completed);
      assert(f.watch.result().requested == false && f.watch.result().overdue == false);
      assert(f.diag.attempt() == 0 && !f.pressure.shutdown().trace().number);
    }
  }
}

static void late_or_discontinuous_evidence_cannot_date_a_boot_stop_on_a_plateau() {
  enum Case { Late, PressureGap, Invalid, NewSeries };
  for (auto test : {Late, PressureGap, Invalid, NewSeries}) {
    CycleFake f;
    f.sample(40);
    approach_stop(f, 97.35);
    f.sample(test == Invalid ? NAN : 49);
    if (test == NewSeries) ++f.level.series;
    f.sample(56, test == PressureGap ? 151 : 50, 97.35, test == Late ? 1 : 0);
    assert(!f.result().endpoint_ms);
    // A repeated high is still part of the original surge.
    f.sample(56, test == Late ? 49 : 50);
    assert(!f.result().endpoint_ms && f.diag.attempt() == 0);
    assert(!f.result().recovered);
  }
}

int main() {
  renewed_filling_at_shutdown_keeps_the_witnessed_stop_rules();
  a_late_level_or_a_new_gap_still_requires_normal_grace();
  earlier_recovery_clears_the_old_watch_before_the_new_stop();
  an_ambiguous_endpoint_alone_cannot_cancel_an_earlier_deadline_or_alarm();
  a_surge_cannot_arm_from_a_low_replaced_in_the_same_millisecond();
  a_tied_report_can_confirm_a_surge_but_cannot_precede_a_drop();
  a_supported_level_can_prove_recovery_between_conversions();
  a_level_before_a_pressure_drop_preserves_the_stop_and_next_retry();
  only_levels_strictly_before_the_drop_can_prove_filling();
  a_level_without_continuous_high_pressure_cannot_establish_a_boot_fill();
  a_boot_fill_freezes_the_first_supported_surge_before_a_long_flush();
  late_or_discontinuous_evidence_cannot_date_a_boot_stop_on_a_plateau();
  std::puts("Refill timing scenarios passed");
}
