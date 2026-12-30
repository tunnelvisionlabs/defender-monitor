#include "water_demand.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;
using Progress = RefillProgress;
using Phase = RatePhase;

static void withheld(DemandResult result) {
  assert(std::isnan(result.gpm) && !result.production_assumed.has_value());
}

static void demand(DemandResult result, double expected, bool assumed) {
  assert(result.gpm == expected && result.production_assumed == assumed);
}

static RateResult measured(double q) {
  return {q, 20, 3, RateMethod::Recent, RateEvidence::CurrentPhase};
}

static void residual_survives_the_display_allowance_and_implausible_fills() {
  auto running = [](double q, double u = 0.30, double p = 3) {
    return estimate_demand(measured(q), Phase::Running, Progress::Unverified, p, u);
  };
  for (double q : {-3.30, -3.00, -2.70}) {
    const auto result = running(q);
    demand(result, 0, true);
    assert(result.inferred_gpm == std::round((q + 3) * 100) / 100);
  }
  demand(running(-2.69), 0.31, true);
  demand(running(-3.11), 0, true);
  withheld(running(-3.11, 0.10));
  withheld(running(-3.31));
  assert(running(-3.31).inferred_gpm == -0.31);
  demand(running(4), 7, true);
  demand(running(0), 3, true);
  demand(running(-2.9999, 0), 0.0001, true);
  withheld(running(1, NAN));
  withheld(running(1, 1.05));
  withheld(running(1, 0, NAN));
  withheld(running(1, 0, 0));
}

static void only_verified_off_or_confirmed_production_can_explain_movement() {
  for (auto progress : {Progress::Clear, Progress::Pending, Progress::Overdue}) {
    demand(estimate_demand(measured(0.1), Phase::Off, progress, NAN, NAN), 0.1, false);
    demand(estimate_demand(measured(0), Phase::Off, progress, 3, 0.30), 0, false);
    withheld(estimate_demand(measured(-1), Phase::Off, progress, 3, 0.30));
  }
  withheld(estimate_demand(measured(4), Phase::Off, Progress::Unverified, 3, 0.30));
  for (auto phase : {Phase::Off, Phase::Running}) {
    withheld(estimate_demand(measured(4), phase, Progress::InterruptionGrace, 3, 0.30));
    withheld(estimate_demand({}, phase, Progress::Clear, 3, 0.30));
    auto fit = measured(4);
    fit.evidence = RateEvidence::CrossesTransition;
    withheld(estimate_demand(fit, phase, Progress::Clear, 3, 0.30));
  }
  for (auto phase : {Phase::Unknown, Phase::Starting, Phase::Engaged, Phase::Shutdown,
                     Phase::Failed})
    withheld(estimate_demand(measured(3), phase, Progress::Clear, 3, 0.30));
}

static void edits_persist_only_on_valid_steps_and_invalid_storage_uses_defaults() {
  TemplateNumberFake p(3), u(0.30f);
  p.saved = NAN;
  u.saved = 0.31f;
  p.setup();
  u.setup();
  WaterDemand monitor;
  monitor.restore(p, u);
  assert(p.state == 3 && u.state == 0.30f);
  auto set_p = [&](float x) {
    p.request(x, [&](float v) { monitor.edit(p, WaterDemand::Setting::Production, v); });
  };
  auto set_u = [&](float x) {
    u.request(x, [&](float v) { monitor.edit(u, WaterDemand::Setting::Uncertainty, v); });
  };
  set_p(0.05f);
  set_u(0);
  assert(p.saved == 0.05f && u.saved == 0);
  set_p(30);
  set_u(1);
  assert(p.saved == 30 && u.saved == 1);
  for (float x : {0.f, -1.f, 30.05f, 3.01f, NAN, INFINITY}) set_p(x);
  for (float x : {-0.05f, 1.05f, 0.01f, NAN, INFINITY}) set_u(x);
  assert(p.state == 30 && p.saved == 30 && u.state == 1 && u.saved == 1);
  set_p(3.15f);
  set_u(0.15f);
  p.setup();
  u.setup();
  WaterDemand rebooted;
  rebooted.restore(p, u);
  assert(rebooted.production_gpm() == 3.15 && u.state == 0.15f);
}

// API initial state on reconnect comes from local entities even when
// changes were made with no subscribers. Unknown leaves the old bit intact.
struct Reading {
  float state = NAN;
  bool published = false;
  bool has_state() const { return published; }
  void publish_state(float value) { state = value; published = true; }
};
struct Flag {
  bool known = false, state = false;
  bool has_state() const { return known; }
  void publish_state(bool value) { state = value; known = true; }
  void invalidate_state() { known = false; }
};

static void setting_edits_recheck_a_held_fill_without_renewing_it() {
  WaterDemand monitor;
  TemplateNumberFake p(3), u(0.30f);
  monitor.restore(p, u);
  TankLevel level;
  Reading reading;
  Flag flag;
  auto poll = [&](uint64_t now) {
    assert(monitor.poll(now, level, Phase::Running, 1, now, Progress::Unverified));
    monitor.publish(reading, flag);
  };
  for (unsigned t : {0, 10, 20}) {
    level.observed_at_ms = t * 1000;
    level.available_gallons = 60 + 3.11 * t / 60;
    poll(t * 1000);
  }
  assert(reading.state == 0 && flag.has_state() && flag.state);
  monitor.edit(u, WaterDemand::Setting::Uncertainty, 0.1f);
  poll(20100);
  assert(std::isnan(reading.state) && !flag.has_state());
  assert(monitor.rates().result().age_s == 0.1 && monitor.rates().result().gpm == -3.11);
  monitor.edit(p, WaterDemand::Setting::Production, 3.5f);
  poll(20200);
  assert(reading.state == 0.39f && flag.has_state() && flag.state);
  assert(monitor.rates().result().age_s == 0.2 && monitor.rates().result().span_s == 20);
  poll(50000);
  monitor.edit(p, WaterDemand::Setting::Production, 4);
  poll(50001);
  assert(std::isnan(reading.state) && !flag.has_state());
}

static void verified_quiet_zero_clears_with_eligibility() {
  WaterDemand monitor;
  TankLevel level;
  level.observed_at_ms = 0;
  level.available_gallons = 80;
  Reading reading;
  Flag flag;
  auto poll = [&](uint64_t now, Progress progress) {
    assert(monitor.poll(now, level, Phase::Off, 0, now, progress));
    monitor.publish(reading, flag);
  };
  poll(0, Progress::Clear);
  assert(!flag.has_state());
  poll(121000, Progress::Clear);
  assert(!monitor.rates().result().measured());
  assert(reading.state == 0 && flag.has_state() && !flag.state);
  poll(121001, Progress::Pending);
  assert(std::isnan(reading.state) && !flag.has_state());
  poll(121002, Progress::Clear);
  assert(reading.state == 0 && flag.has_state() && !flag.state);
}

int main() {
  residual_survives_the_display_allowance_and_implausible_fills();
  only_verified_off_or_confirmed_production_can_explain_movement();
  edits_persist_only_on_valid_steps_and_invalid_storage_uses_defaults();
  setting_edits_recheck_a_held_fill_without_renewing_it();
  verified_quiet_zero_clears_with_eligibility();
  std::puts("Water demand scenarios passed");
}
