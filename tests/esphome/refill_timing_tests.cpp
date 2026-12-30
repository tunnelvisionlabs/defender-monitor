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

static void an_ambiguous_endpoint_alone_cannot_cancel_an_earlier_deadline_or_alarm() {
  for (bool expired : {false, true}) {
    CycleFake f;
    TemplateNumberFake start{96};
    f.watch.start.restore(start);
    f.idle();
    f.observe(95.5);
    if (expired) f.hold(0, 120000);
    f.start();
    f.engage();
    f.hold(40, 9950);  // Just short of 15 s of supported recovery.
    const auto &watch = f.watch.result();
    assert(watch.remaining_s == (expired ? 0 : 105));
    f.sample(NAN);
    approach_stop(f, 97);
    f.sample(49);
    f.sample(56, 50, 97);
    assert(f.result().recovered && f.result().outcome == RefillOutcome::Unknown);
    f.hold(25, 3000);
    f.sample(7);
    assert(watch.remaining_s == (expired ? 0 : 102));
    assert(watch.reason == (expired ? RefillReason::FailedToStart : RefillReason::AwaitingStart));
  }
}

static void direct_return(Stop stop, bool at_boot, int first_psi, bool together) {
  CycleFake f;
  if (at_boot) {
    f.sample(40);
  } else {
    witnessed_fill(f);
    f.sample(NAN);
  }
  approach_stop(f, stop.gallons);
  f.sample(40);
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

  // Residual pressure must allow a real retry even without a startup at boot.
  assert(f.diag.attempt() == (at_boot ? 0u : 1u));
  f.start();
  f.engage();
  f.run();
  assert(f.diag.attempt() == (at_boot ? 1u : 2u) && f.result().sustained);
  assert(f.watch.result().requested == true && f.watch.result().overdue == false);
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

static void a_boot_fill_uses_the_pressure_before_the_final_report_to_detect_a_surge() {
  CycleFake f;
  f.sample(40);
  approach_stop(f, 97.35);
  f.sample(40);
  f.sample(56, 50, 97.35, -1);
  assert(f.result().state == OperatingState::WaitingForFlush && f.result().endpoint_ms == f.now);
  assert(f.result().outcome == RefillOutcome::Completed && f.diag.attempt() == 0);
}

int main() {
  renewed_filling_at_shutdown_keeps_the_witnessed_stop_rules();
  a_late_level_or_a_new_gap_still_requires_normal_grace();
  an_ambiguous_endpoint_alone_cannot_cancel_an_earlier_deadline_or_alarm();
  a_level_before_a_pressure_drop_preserves_the_stop_and_next_retry();
  a_level_without_continuous_high_pressure_cannot_establish_a_boot_fill();
  a_boot_fill_uses_the_pressure_before_the_final_report_to_detect_a_surge();
  std::puts("Refill timing scenarios passed");
}
