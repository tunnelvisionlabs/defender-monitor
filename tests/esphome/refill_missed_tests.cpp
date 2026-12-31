#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

static void rising(CycleFake &f, double initial = 75) {
  f.sample(38, 0, initial);
  for (int i = 1; i <= 7; ++i) {
    f.hold(38, 2950);
    f.sample(38, 50, initial + i / 10.0);
    if (i < 7) assert(f.result().state == OperatingState::Unknown);
  }
  assert(f.result().state == OperatingState::Running && f.result().recovered);
  assert(f.result().outcome == RefillOutcome::InProgress && !f.result().sustained);
  assert(f.diag.attempt() == 0 && f.diag.phase() == PressureDiagnostics::Phase::Unknown);
  assert(!f.pressure.startup().active() && f.pressure.recognition().engagement_ms == -1);
}

static void the_first_witnessed_start_is_independent_of_a_recovered_fill() {
  for (int path : {0, 1, 2, 3}) {
    CycleFake f;
    if (path == 2) f.pressure.settings().idle = 10;
    rising(f);
    f.hold(18, 1000);  // Leaving radar averaging mode cannot by itself end a fill.
    assert(f.result().state == OperatingState::Running);
    const bool full = path != 3;
    f.observe(full ? 97 : 94);
    f.hold(38, 5950);
    f.sample(path == 0 ? 15 : 60, 50, full ? 97 : 95);
    const auto stop = f.now;
    assert(f.result().endpoint_ms == stop);
    if (path == 2) {
      assert(f.result().state == OperatingState::WaitingForFlush);
      // Below the 15 psi retry limit, but still in the recovered flush pause.
      f.hold(14, 9950);
      f.sample(38, 50, 95);
      f.hold(38, 950);
      assert(f.result().state == OperatingState::WaitingForFlush);
      f.sample(53);
      assert(f.result().state == OperatingState::Flushing && f.diag.attempt() == 0);
    }
    f.sample(10);
    assert(f.result().state == (full ? OperatingState::Idle : OperatingState::Fault));
    assert(f.result().outcome == (full ? RefillOutcome::Completed : RefillOutcome::Interrupted));
    assert(f.result().endpoint_ms == stop && !f.pressure.shutdown().trace().number);
    if (path == 2) f.hold(7, 2000);
    else f.idle();
    f.start();
    assert(f.diag.attempt() == 1 && !f.result().recovered && !f.result().endpoint_ms);
    f.engage();
    f.run();
    f.observe(64);
    f.hold(40, 5950);
    f.sample(60, 50, 65);
    assert(f.result().outcome == RefillOutcome::Interrupted);
  }
}

static void residual_retry_needs_a_witnessed_end_and_continuous_low_dwell() {
  CycleFake boot;
  boot.hold(7, 10000);
  boot.start();
  assert(boot.diag.attempt() == 0);

  enum Case { Exact, Short, Gap };
  for (auto test : {Exact, Short, Gap}) {
    CycleFake f;
    rising(f);
    f.sample(7);  // Direct return to low without a shutdown surge.
    f.hold(7, test == Short ? 1950 : 2000);
    assert(f.diag.attempt() == 0);
    f.sample(20, test == Gap ? 151 : 50);
    assert(f.diag.attempt() == (test == Exact ? 1u : 0u));
  }
}

static void a_hidden_stop_starts_normal_supervision_after_a_fresh_low_dwell() {
  for (float residual : {0.f, 7.f}) {
    CycleFake f;
    rising(f, 41);
    f.sample(NAN);
    const auto &watch = f.watch.result();
    f.hold(residual, 2000);  // The first valid conversion was 50 ms into the hold.
    assert(!f.cycle.off() && !f.watch.live() && std::isnan(watch.remaining_s));
    f.sample(residual);
    assert(f.cycle.off() && f.diag.attempt() == 0);
    assert(!f.result().endpoint_ms && f.result().outcome == RefillOutcome::Unknown);
    assert(watch.requested == true && watch.overdue == false);
    assert(watch.reason == RefillReason::AwaitingStart && watch.remaining_s == 120);

    // Crossing 40 gal cannot defer the watch already running at 41.7 gal.
    f.hold(residual, 3000);
    f.observe(41.7);
    for (int i = 1; i <= 27; ++i) {
      f.hold(residual, 1000);
      f.observe((417 - i) / 10.0);
    }
    assert(watch.remaining_s == 90);
    f.hold(residual, 60000);
    f.observe(39);
    f.hold(residual, 29000);
    assert(watch.overdue == false && watch.remaining_s == 1);
    f.hold(residual, 1000);
    assert(watch.overdue == true && watch.reason == RefillReason::FailedToStart);
    f.hold(residual, 30000);
    f.observe(39);
    f.hold(residual, 60000);
    f.observe(39);  // 180 s since the draw stopped.
    assert(watch.overdue == true && watch.remaining_s == 0);
    assert(!f.result().endpoint_ms && f.result().outcome == RefillOutcome::Unknown);

    f.start();
    assert(f.diag.attempt() == 1 && f.result().state == OperatingState::Starting);
    f.engage();
    f.hold(40, 9950);
    assert(watch.overdue == true && watch.reason == RefillReason::FailedToStart);
    f.sample(40);
    assert(f.result().sustained && watch.requested == true && watch.overdue == false);
    assert(watch.reason == RefillReason::None && std::isnan(watch.remaining_s));
  }
}

static void a_hidden_stop_cannot_bypass_the_idle_limit_or_bridge_a_second_gap() {
  CycleFake f;
  f.pressure.settings().idle = 10;
  rising(f);
  f.sample(NAN);
  f.hold(14, 3000);
  assert(!f.cycle.off());
  f.start();
  assert(f.diag.attempt() == 0);

  f.hold(7, 2000);
  f.sample(7, 151);
  f.hold(7, 1950);
  assert(!f.cycle.off());
  f.sample(7);
  assert(f.cycle.off() && !f.result().endpoint_ms && f.watch.result().remaining_s == 120);
}

static void the_first_retry_keeps_interruption_grace_until_recovery() {
  CycleFake f;
  rising(f);
  f.hold(38, 5950);
  f.sample(60, 50, 76);
  f.sample(7);
  const auto &watch = f.watch.result();
  assert(f.result().outcome == RefillOutcome::Interrupted && watch.remaining_s == 20);
  f.hold(7, 9950);
  f.start();
  assert(f.diag.attempt() == 1 && f.result().state == OperatingState::Starting);
  assert(!f.result().recovered && !f.result().endpoint_ms && watch.remaining_s == 10);
  f.engage();
  f.hold(40, 4950);
  assert(watch.overdue == false && watch.remaining_s == 1);
  f.sample(40);
  assert(watch.overdue == true && watch.reason == RefillReason::StoppedBeforeFull);
  f.hold(40, 4950);
  assert(watch.overdue == true);
  f.sample(40);  // 15 seconds from the witnessed rise.
  assert(f.result().sustained && watch.requested == true && watch.overdue == false);
  assert(watch.reason == RefillReason::None && std::isnan(watch.remaining_s));
}

static void a_first_level_just_before_the_next_conversion_keeps_its_time() {
  CycleFake f;
  f.sample(38, 0);
  f.level.available_gallons = 75;
  f.level.observed_at_ms = 20;
  ++f.level.series;
  f.sample(38, 50);
  f.hold(38, 9970);
  f.observe(75.2);
  f.hold(38, 10000);
  f.observe(75.4);
  assert(f.result().recovered && f.now == 20020);
}

static void only_continuous_pressurized_filling_supports_recovery() {
  enum Case { Falling, Flat, Step, Missing, Recalibrated, PressureLost, Gap, Low, Edited, Cached };
  for (Case test : {Falling, Flat, Step, Missing, Recalibrated, PressureLost, Gap, Low, Edited, Cached}) {
    CycleFake f;
    f.sample(38, 0, 75);
    for (int i = 1; i <= 7; ++i) {
      f.hold(38, 2800);
      if (i == 5) {
        if (test == Missing) f.observe(NAN);
        if (test == Recalibrated) ++f.level.revision;
        if (test == PressureLost) f.sample(NAN);
        if (test == Gap) f.sample(38, 151);
        if (test == Low) f.sample(20);
        if (test == Edited) f.pressure.settings().shutdown_rise = 9;
      }
      f.hold(38, 3000 * i - f.now);
      if (test != Cached)
        f.observe(test == Flat ? 75 : test == Step ? 76 : 75 + (test == Falling ? -i : i) / 10.0);
    }
    assert(f.result().state == OperatingState::Unknown && f.diag.attempt() == 0);
    f.idle();
    assert(f.result().state == OperatingState::Idle && !f.result().endpoint_ms);
    f.start();
    assert(f.diag.attempt() == 1 && f.result().state == OperatingState::Starting);
  }
}

static void gaps_cannot_create_a_stop_and_a_full_baseline_has_no_endpoint() {
  for (bool pressure : {true, false}) {
    CycleFake f;
    rising(f);
    if (pressure) f.sample(NAN);
    else f.observe(NAN);
    assert(f.result().state == OperatingState::Unknown && !f.result().endpoint_ms);
    f.idle();
    f.observe(97);
    f.hold(0, 6000);
    assert(!f.result().high_idle);
    f.observe(97.2);
    assert(f.result().high_idle && f.result().outcome == RefillOutcome::Unknown);
    assert(!f.result().endpoint_ms);
  }
}

static void a_short_boot_fill_and_invalid_edits_cannot_manufacture_success() {
  CycleFake f;
  f.sample(38, 0, 96);
  f.hold(38, 10000);
  f.observe(97);
  f.idle();
  f.observe(97);
  f.hold(0, 6000);
  f.observe(97);
  assert(f.result().high_idle && !f.result().endpoint_ms && f.diag.attempt() == 0);
  TemplateNumberFake full{100}, tolerance{3};
  for (float x : {NAN, -1.f, 1.01f, 10000.1f}) {
    full.request(x, [&](float v) { f.cycle.full.edit(full, v); });
    tolerance.request(x, [&](float v) { f.cycle.tolerance.edit(tolerance, v); });
    assert(full.saved == 100 && tolerance.saved == 3);
  }
  full.saved = NAN;
  tolerance.saved = 101;
  full.setup();
  tolerance.setup();
  f.cycle.full.restore(full);
  f.cycle.tolerance.restore(tolerance);
  assert(full.state == 0 && tolerance.state == 3 && std::isnan(f.cycle.high_gallons()));
}

int main() {
  the_first_witnessed_start_is_independent_of_a_recovered_fill();
  residual_retry_needs_a_witnessed_end_and_continuous_low_dwell();
  a_hidden_stop_starts_normal_supervision_after_a_fresh_low_dwell();
  a_hidden_stop_cannot_bypass_the_idle_limit_or_bridge_a_second_gap();
  the_first_retry_keeps_interruption_grace_until_recovery();
  a_first_level_just_before_the_next_conversion_keeps_its_time();
  only_continuous_pressurized_filling_supports_recovery();
  gaps_cannot_create_a_stop_and_a_full_baseline_has_no_endpoint();
  a_short_boot_fill_and_invalid_edits_cannot_manufacture_success();
  std::puts("Recovered refill scenarios passed");
}
