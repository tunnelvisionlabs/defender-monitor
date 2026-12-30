#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

static void rising(CycleFake &f) {
  f.sample(38, 0, 75);
  for (int i = 1; i <= 7; ++i) {
    f.hold(38, 2950);
    f.sample(38, 50, 75 + i / 10.0);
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
      f.hold(25, 9950);
      f.sample(38, 50, 95);
      f.hold(38, 950);
      assert(f.result().state == OperatingState::WaitingForFlush);
      f.sample(53);
      assert(f.result().state == OperatingState::Flushing);
    }
    f.sample(10);
    assert(f.result().state == (full ? OperatingState::Idle : OperatingState::Fault));
    assert(f.result().outcome == (full ? RefillOutcome::Completed : RefillOutcome::Interrupted));
    assert(f.result().endpoint_ms == stop && !f.pressure.shutdown().trace().number);
    f.idle();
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
  a_first_level_just_before_the_next_conversion_keeps_its_time();
  only_continuous_pressurized_filling_supports_recovery();
  gaps_cannot_create_a_stop_and_a_full_baseline_has_no_endpoint();
  a_short_boot_fill_and_invalid_edits_cannot_manufacture_success();
  std::puts("Recovered refill scenarios passed");
}
