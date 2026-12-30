#include "myron.h"
#include "tank_volume.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using water_monitor::MyronRecorder;
using water_monitor::TdsEstimate;

// The native sensor stores its unrounded local state before on_value runs.
// Neither calibration edits nor client reads issue new recorder conversions.
struct WaterQuality {
  TemplateNumberFake factor{0.55f};
  TdsEstimate tds;
  float conductivity = NAN, ppm = NAN;

  void boot() {
    conductivity = ppm = NAN;
    factor.setup();
    tds.factor.restore(factor);
  }

  void report(float microsiemens_per_cm) {
    conductivity = microsiemens_per_cm;
    ppm = tds.ppm(conductivity);
  }

  bool edit(float value) {
    bool changed = false;
    factor.request(value, [&](float x) {
      changed = tds.factor.edit(factor, x);
      if (changed) ppm = tds.ppm(conductivity);
    });
    return changed;
  }

  void expect(float expected) const {
    assert(std::fabs(ppm - expected) < 0.001f);
  }
};

static void edits_use_the_same_unrounded_conductivity_and_preserve_it() {
  WaterQuality water;
  water.boot();
  assert(water.factor.state == 0.55f && std::isnan(water.ppm));
  water.report(20);
  water.expect(11);
  assert(water.edit(0.50f));
  water.expect(10);
  assert(water.conductivity == 20);
  water.report(20.547f);  // Displayed to one decimal place by the source.
  water.expect(10.2735f);
  assert(water.edit(0.55f));
  water.expect(11.30085f);
  assert(water.conductivity == 20.547f);
}

static void loss_clears_the_estimate_until_a_new_report_even_after_an_edit_or_reboot() {
  WaterQuality water;
  water.boot();
  water.report(20.5f);
  water.expect(11.275f);
  assert(water.edit(0.50f));
  water.expect(10.25f);
  for (float invalid : {0.f, -1.f, 0.555f, 1.01f, NAN, INFINITY, -INFINITY}) {
    assert(!water.edit(invalid));
    assert(water.factor.state == 0.50f && water.factor.saved == 0.50f);
    water.expect(10.25f);
  }
  water.report(NAN);
  assert(std::isnan(water.ppm));
  assert(water.edit(0.60f) && std::isnan(water.ppm));
  water.report(20.5f);
  water.expect(12.3f);
  water.boot();
  assert(water.factor.state == 0.60f && std::isnan(water.ppm));
  assert(water.edit(0.61f) && std::isnan(water.ppm));
  assert(water.edit(0.60f) && std::isnan(water.ppm));
  water.report(20.5f);
  water.expect(12.3f);
  for (float invalid : {-0.01f, NAN, INFINITY, -INFINITY}) {
    water.report(invalid);
    assert(std::isnan(water.ppm));
    water.report(0);
    water.expect(0);
  }
}

static void invalid_preferences_restore_the_default_and_each_hundredth_is_accepted() {
  WaterQuality water;
  for (float bad : {0.f, 0.555f, 1.01f, NAN, INFINITY}) {
    water.factor.saved = bad;
    water.boot();
    assert(water.factor.state == 0.55f && !water.edit(0.55f));
    water.report(20);
    water.expect(11);
  }
  for (int i = 1; i <= 100; ++i) {
    assert(water.edit(i / 100.f));
    water.expect(i / 5.f);
  }
}

static void recorder_faults_and_timeout_are_distinct_from_numeric_zero() {
  MyronRecorder recorder;
  WaterQuality water;
  water.boot();
  water.report(recorder.report(4.1f, 0).value());
  water.expect(11.275f);
  // A smaller change has not passed the original reporting gate.
  assert(!recorder.report(4.12f, 1000));
  assert(water.edit(0.50f));
  water.expect(10.25f);
  assert(water.conductivity == 20.5f);
  // The existing ADC timeout supplies NaN after 5 s of silence.
  water.report(recorder.report(NAN, 6000).value());
  assert(std::isnan(water.conductivity) && std::isnan(water.ppm));
  assert(water.edit(0.60f) && std::isnan(water.ppm));
  water.report(recorder.report(4.1f, 7000).value());
  water.expect(12.3f);
  uint32_t now = 7000;
  for (float volts : {0.f, 0.005f, 10.001f, INFINITY}) {
    water.report(recorder.report(volts, now += 1000).value());
    assert(std::isnan(water.ppm) && std::isnan(water.conductivity));
    water.report(recorder.report(10, now += 1000).value());
    assert(water.conductivity == 50);
    water.expect(30);
  }
  assert(!recorder.report(10, now + 59000));
  assert(recorder.report(10, now + 60000).value() == 50);
}

static void a_missing_source_leaves_the_other_local_measurement_usable() {
  WaterQuality water;
  water.boot();
  water_monitor::TankVolume tank;
  TemplateNumberFake empty{1000}, scale{2};
  tank.restore(empty, scale);
  water.report(20);
  water.expect(11);
  assert(std::isnan(tank.level().available_gallons));
  tank.observe(0.9746f, 100, true);
  water.report(NAN);
  assert(std::isnan(water.ppm) && std::fabs(tank.level().available_gallons - 2) < 0.001);
  water.report(20);
  tank.observe(NAN, 1100, false);
  assert(std::isnan(tank.level().available_gallons));
  water.expect(11);
}

int main() {
  edits_use_the_same_unrounded_conductivity_and_preserve_it();
  loss_clears_the_estimate_until_a_new_report_even_after_an_edit_or_reboot();
  invalid_preferences_restore_the_default_and_each_hundredth_is_accepted();
  recorder_faults_and_timeout_are_distinct_from_numeric_zero();
  a_missing_source_leaves_the_other_local_measurement_usable();
  std::puts("Myron conductivity and TDS scenarios passed");
}
