#include "reporting_gate.h"
#include "pressure_loop.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <limits>

using water_monitor::NumericReportGate;
using water_monitor::PressureLoop;

static void slight_underrange_holds_zero_until_positive_pressure_returns() {
  PressureLoop loop;
  const auto start = loop.update(0.479875f, 0);  // one ADC count below 4 mA
  assert(start.publish && start.psi == 0.0f);
  const auto low = loop.update(0.468f, 1000);
  assert(!low.publish && low.psi == 0.0f);
  const auto noise = loop.update(0.485875f, 2000);
  assert(!noise.publish && noise.psi == 0.0f);
  const auto heartbeat = loop.update(0.482f, 60000);
  assert(heartbeat.publish && heartbeat.psi == 0.0f);
  const auto released = loop.update(0.486f, 61000);
  assert(released.publish && std::fabs(released.psi - 0.3125f) < 0.0001f);
  const auto falling = loop.update(0.482f, 62000);
  assert(!falling.publish && falling.psi > 0.1f);
  const auto zero = loop.update(0.480f, 63000);
  assert(zero.publish && zero.psi == 0.0f);
  assert(!loop.update(0.479f, 64000).publish);
}

static void loop_fault_overrides_zero_and_recovery_starts_fresh() {
  for (const float fault : {0.0f, 0.467875f, 2.400125f, NAN,
                            std::numeric_limits<float>::infinity()}) {
    PressureLoop loop;
    assert(loop.update(0.479f, 0).psi == 0.0f);
    const auto lost = loop.update(fault, 1000);
    assert(lost.publish && std::isnan(lost.psi));
    assert(!loop.update(fault, 2000).publish);
    const auto restored = loop.update(0.482f, 3000);
    assert(restored.publish && restored.psi > 0.1f);
    const auto zero = loop.update(0.479f, 4000);
    assert(zero.publish && zero.psi == 0.0f);
  }
}

static void normal_pressure_retains_scaling_and_reporting_limits() {
  PressureLoop loop;
  const auto mid = loop.update(1.440f, 0);
  assert(mid.publish && std::fabs(mid.psi - 50.0f) < 0.0001f);
  assert(!loop.update(1.45f, 1000).publish);
  assert(loop.update(1.46f, 2000).publish);
  const auto high = loop.update(2.4f, 3000);
  assert(high.publish && std::fabs(high.psi - 100.0f) < 0.0001f);
}

static void gradual_pressure_change_is_not_lost() {
  NumericReportGate pressure(60000, 1.0f);
  assert(pressure.should_publish(40.0f, 0));
  assert(!pressure.should_publish(40.4f, 1000));
  assert(!pressure.should_publish(40.8f, 2000));
  assert(pressure.should_publish(41.0f, 3000));
  assert(!pressure.should_publish(40.1f, 4000));
  assert(pressure.should_publish(40.0f, 5000));
}

static void refresh_uses_time_since_last_publication() {
  NumericReportGate pressure(60000, 1.0f);
  assert(pressure.should_publish(20.0f, 0));
  assert(pressure.should_publish(22.0f, 20000));
  assert(!pressure.should_publish(22.0f, 60000));
  assert(pressure.should_publish(22.0f, 80000));
}

static void invalid_and_recovered_readings_are_immediate() {
  NumericReportGate pressure(60000, 1.0f);
  assert(pressure.should_publish(30.0f, 100));
  assert(pressure.should_publish(NAN, 1000));
  assert(!pressure.should_publish(NAN, 2000));
  assert(!pressure.should_publish(NAN, 100000));
  assert(pressure.should_publish(30.0f, 100001));
}

static void diagnostics_are_periodic_with_prompt_fault_transitions() {
  NumericReportGate diagnostic(60000);
  assert(diagnostic.should_publish(1.0f, 0));
  assert(!diagnostic.should_publish(2.0f, 1000));
  assert(diagnostic.should_publish(2.0f, 60000));
  assert(diagnostic.should_publish(NAN, 61000));
  assert(diagnostic.should_publish(1.5f, 62000));
}

static void steady_reporting_survives_millis_wraparound() {
  NumericReportGate pressure(60000, 1.0f);
  constexpr uint32_t initial = std::numeric_limits<uint32_t>::max() - 999;
  assert(pressure.should_publish(5.0f, initial));
  assert(!pressure.should_publish(5.0f, 0));
  assert(pressure.should_publish(5.0f, 59000));
}

int main() {
  slight_underrange_holds_zero_until_positive_pressure_returns();
  loop_fault_overrides_zero_and_recovery_starts_fresh();
  normal_pressure_retains_scaling_and_reporting_limits();
  gradual_pressure_change_is_not_lost();
  refresh_uses_time_since_last_publication();
  invalid_and_recovered_readings_are_immediate();
  diagnostics_are_periodic_with_prompt_fault_transitions();
  steady_reporting_survives_millis_wraparound();
  std::puts("Reporting gate scenarios passed");
}
