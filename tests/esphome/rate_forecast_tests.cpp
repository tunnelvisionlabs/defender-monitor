#include "rate_forecast.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace water_monitor;
using comparison::project;

static RateResult fit(double q, RateEvidence evidence = RateEvidence::CurrentPhase) {
  return {q, 40, 0, RateMethod::Recent, evidence};
}

static void expect(comparison::Clock clock, const char *status, double minutes = NAN) {
  assert(std::strcmp(clock.status, status) == 0);
  assert(std::isnan(minutes) ? std::isnan(clock.minutes) : std::abs(clock.minutes - minutes) <= 0.001);
}

static void only_an_off_interval_can_credit_a_future_refill() {
  const auto idle = project(fit(5), RatePhase::Off, 60);
  expect(idle.primary, "expected_refill", 24);
  expect(idle.no_refill, "depleting", 12);
  expect(project(fit(2.69), RatePhase::Off, 60).primary, "no_projected_depletion_if_refill_starts");
  for (double q : {2.70, 3.30})
    expect(project(fit(q), RatePhase::Off, 60).primary, "approximately_balanced");
  expect(project(fit(0.10), RatePhase::Off, 60).no_refill, "depleting", 600);
  const auto mixed = project(fit(5, RateEvidence::CrossesTransition), RatePhase::Off, 60);
  assert(std::isnan(mixed.demand.gpm));
  expect(mixed.primary, "at_current_discharge", 12);
  expect(mixed.no_refill, "demand_uncertain");
}

static void running_uses_net_loss_and_inferred_demand_for_separate_clocks() {
  const auto slower = project(fit(1.2), RatePhase::Running, 73.8);
  expect(slower.primary, "at_current_discharge", 61.5);
  expect(slower.no_refill, "depleting", 73.8 / 4.2);
  const auto filling = project(fit(-1), RatePhase::Running, 60);
  expect(filling.primary, "no_projected_depletion");
  expect(filling.no_refill, "depleting", 30);
  for (double q : {-0.30, 0.30})
    expect(project(fit(q), RatePhase::Running, 60).primary, "approximately_balanced");
  for (double q : {-3.30, -3.00, -2.70}) {
    const auto fill = project(fit(q), RatePhase::Running, 60);
    assert(fill.demand.gpm == 0);
    expect(fill.no_refill, q == -3 ? "no_projected_depletion" : "approximately_balanced");
  }
  expect(project(fit(-3.31), RatePhase::Running, 60).no_refill, "demand_uncertain");
  expect(project(fit(-2.69), RatePhase::Running, 60).no_refill, "depleting", 60 / 0.31);
}

static void a_missing_duration_is_distinct_from_verified_empty() {
  const RateResult quiet{0, NAN, NAN, RateMethod::QuietIdle, RateEvidence::QuietIdle};
  const RateResult collecting{NAN, NAN, NAN, RateMethod::None, RateEvidence::Collecting};
  for (auto clock : {project(quiet, RatePhase::Off, 60).primary,
                     project(quiet, RatePhase::Off, 60).no_refill})
    expect(clock, "no_recent_level_change");
  const auto forming = project(collecting, RatePhase::Running, 60);
  expect(forming.primary, "establishing_estimate");
  expect(forming.no_refill, "establishing_estimate");
  const auto lost = project(fit(2), RatePhase::Unknown, 60);
  expect(lost.primary, "source_unavailable");
  expect(lost.no_refill, "source_unavailable");
  const auto empty = project({}, RatePhase::Unknown, 0);
  expect(empty.primary, "empty", 0);
  expect(empty.no_refill, "empty", 0);
}

int main() {
  only_an_off_interval_can_credit_a_future_refill();
  running_uses_net_loss_and_inferred_demand_for_separate_clocks();
  a_missing_duration_is_distinct_from_verified_empty();
  std::puts("Offline forecast comparison passed");
}
