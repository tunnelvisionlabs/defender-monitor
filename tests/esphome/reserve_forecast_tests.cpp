#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"
#include "reserve_forecast.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;
using Phase = RatePhase;
using Progress = RefillProgress;

static ReserveInput draw(double gallons, double q, Phase phase = Phase::Off,
                         Progress progress = Progress::Clear) {
  return {gallons, {q, 30, 0, RateMethod::Recent, RateEvidence::CurrentPhase},
          phase, progress, 3, 0.30};
}

static void expect(Forecast answer, const char *status, double minutes = NAN) {
  assert(std::string(answer.status) == status);
  assert(std::isnan(minutes) ? std::isnan(answer.minutes) : std::abs(answer.minutes - minutes) <= 0.001);
}

static void pending_uses_delay_even_after_a_level_correction_and_can_empty_before_start() {
  expect(forecast_reserve(draw(60, 5), 40, NAN), "expected_refill", 24);
  auto pending = draw(40, 5, Phase::Off, Progress::Pending);
  expect(forecast_reserve(pending, 40, 15), "expected_refill", 19.625);
  pending.gallons = 40.5;
  expect(forecast_reserve(pending, 40, 15), "expected_refill", 19.875);
  expect(forecast_reserve(pending, 40, NAN), "source_unavailable");
  pending = draw(1, 4, Phase::Off, Progress::Pending);
  pending.production_gpm = NAN;
  pending.balance_gpm = NAN;
  expect(forecast_reserve(pending, 40, 15), "at_current_discharge", 0.25);
  pending.gallons = 0.5;
  expect(forecast_reserve(pending, 40, 15), "at_current_discharge", 0.125);
  expect(forecast_reserve(pending, 40, 0), "source_unavailable");
  expect(forecast_reserve(draw(60, 5), 0, 15), "source_unavailable");
}

static void only_running_or_an_expected_start_can_supply_balance() {
  for (double q : {2.70, 3.0, 3.2999, 3.30, 2.6999999, 3.3000001})
    expect(forecast_reserve(draw(60, q), 40, 15), "approximately_balanced");
  expect(forecast_reserve(draw(60, 2.69), 40, 15), "no_projected_depletion_if_refill_starts");
  expect(forecast_reserve(draw(60, 3.31), 40, 15), "expected_refill", 20 / 3.31 + 40 / 0.31);
  auto input = draw(60, 3);
  input.balance_gpm = 0;
  expect(forecast_reserve(input, 40, 15), "no_projected_depletion_if_refill_starts");
  for (double q : {-0.30, 0., 0.30})
    expect(forecast_reserve(draw(60, q, Phase::Running), 40, 15), "approximately_balanced");
  expect(forecast_reserve(draw(60, -0.31, Phase::Running), 40, 15), "no_projected_depletion");
  expect(forecast_reserve(draw(60, 0.31, Phase::Running), 40, 15), "at_current_discharge", 60 / 0.31);
  input = draw(60, 0.1, Phase::Running);
  input.balance_gpm = 0;
  expect(forecast_reserve(input, 40, 15), "at_current_discharge", 600);
}

static void a_supported_draw_survives_uncertain_history_without_a_future_refill() {
  for (auto phase : {Phase::Starting, Phase::Engaged, Phase::Failed, Phase::Shutdown, Phase::Recovered})
    expect(forecast_reserve(draw(60, 0.1, phase), 40, 15), "at_current_discharge", 600);
  for (auto progress : {Progress::Unverified, Progress::InterruptionGrace, Progress::Overdue}) {
    auto input = draw(60, 5, Phase::Off, progress);
    input.production_gpm = NAN;
    expect(forecast_reserve(input, 0, NAN), "at_current_discharge", 12);
  }
  auto input = draw(60, 5, Phase::Off, Progress::Pending);
  input.interrupted = true;
  expect(forecast_reserve(input, 40, 15), "at_current_discharge", 12);
  input = draw(60, 2, Phase::Running);
  input.production_gpm = NAN;
  expect(forecast_reserve(input, NAN, NAN), "at_current_discharge", 30);
  input.rate.gpm = -1;
  expect(forecast_reserve(input, 40, 15), "no_projected_depletion");
}

static void a_lost_source_clears_native_minutes_and_expiry_cannot_revive_them() {
  ReserveForecast forecast;
  WaterDemand demand;
  TankLevel level;
  Entity<float> time;
  Entity<std::string> reason;
  auto report = [&](int t, Phase phase, const char *status, float minutes = NAN) {
    assert(forecast.poll(demand, t * 1000, level, phase, 0, t * 1000, Progress::Clear, 40));
    forecast.primary().publish(time, reason);
    assert(time.valid && reason.valid && reason.state == status);
    assert(std::isnan(minutes) ? std::isnan(time.state) : std::abs(time.state - minutes) < 0.001);
  };
  for (int t : {0, 10, 20}) {
    level.observed_at_ms = t * 1000;
    level.available_gallons = 60 + (20 - t) / 12.;
    if (t < 20) report(t, Phase::Off, "establishing_estimate");
    else report(t, Phase::Off, "expected_refill", 24);
  }
  report(21, Phase::Unknown, "source_unavailable");
  report(24, Phase::Off, "at_current_discharge", 12);
  report(50, Phase::Off, "at_current_discharge", 12);
  report(51, Phase::Off, "no_recent_level_change");
  level = {};
  report(52, Phase::Off, "source_unavailable");
  level.available_gallons = 0;
  level.observed_at_ms = 53000;
  report(53, Phase::Unknown, "empty", 0);
}

static void a_recovered_fill_loses_its_trend_at_the_shutdown_trigger() {
  CycleFake f;
  WaterDemand demand;
  ReserveForecast forecast;
  auto poll = [&]() {
    forecast.poll(demand, f.now, f.level, f.cycle.rate_phase(f.diag, f.now), f.diag.attempt(),
                  f.diag.last_sample_ms(), f.watch.progress(), f.watch.effective_start_gal());
  };
  for (int t = 0; t <= 42; ++t) {
    if (t) f.hold(38, 950);
    f.sample(38, t ? 50 : 0, 75 + t / 30.);
    poll();
  }
  assert(f.result().recovered && demand.rates().result().gpm == -2);
  expect(forecast.primary(), "no_projected_depletion");
  f.sample(60);
  poll();
  assert(!demand.rates().result().measured());
  expect(forecast.primary(), "establishing_estimate");
}

static Forecast without_refill(ReserveInput in, double uncertainty = 0.30) {
  const auto demand = estimate_demand(in.rate, in.phase, in.progress, in.production_gpm, uncertainty);
  return forecast_without_refill(in, demand, uncertainty);
}

static void a_direct_draw_needs_off_only_evidence_but_no_production_settings() {
  for (auto progress : {Progress::Clear, Progress::Pending, Progress::Overdue}) {
    auto in = draw(60, 0.10, Phase::Off, progress);
    in.production_gpm = in.balance_gpm = NAN;
    in.interrupted = progress == Progress::Overdue;
    expect(without_refill(in, NAN), "depleting", 600);
    in.rate.gpm = 0;
    expect(without_refill(in, NAN), "no_projected_depletion");
    in.rate.gpm = -0.01;
    expect(without_refill(in, NAN), "demand_uncertain");
  }
  for (auto progress : {Progress::InterruptionGrace, Progress::Unverified})
    expect(without_refill(draw(60, 2, Phase::Off, progress)), "demand_uncertain");
}

static void running_residuals_distinguish_balance_from_zero_and_implausible_demand() {
  auto running = [](double q) { return draw(60, q, Phase::Running, Progress::Unverified); };
  expect(without_refill(running(1)), "depleting", 15);
  expect(without_refill(running(-1)), "depleting", 30);
  expect(without_refill(running(-3)), "no_projected_depletion");
  for (double q : {-3.30, -2.70}) expect(without_refill(running(q)), "approximately_balanced");
  expect(without_refill(running(-3.31)), "demand_uncertain");
  expect(without_refill(running(-2.69)), "depleting", 60 / 0.31);
  expect(without_refill(running(-3.11), 0.1), "demand_uncertain");
  auto small = running(-2.8);
  expect(without_refill(small, 0.1), "approximately_balanced");
  small.balance_gpm = 0.1;
  expect(without_refill(small), "approximately_balanced");
  expect(without_refill(small, 0.1), "depleting", 300);
  expect(without_refill(small, NAN), "source_unavailable");
  small.production_gpm = NAN;
  expect(without_refill(small), "source_unavailable");
}

static void transitions_withhold_consumption_until_the_fit_belongs_to_this_attempt() {
  for (auto phase : {Phase::Starting, Phase::Engaged, Phase::Failed, Phase::Recovered, Phase::Shutdown}) {
    auto in = draw(60, 4, phase);
    expect(without_refill(in), "demand_uncertain");
    in.rate = {NAN, NAN, NAN, RateMethod::None, RateEvidence::Collecting};
    expect(without_refill(in), "demand_uncertain");
  }
  auto in = draw(60, 4, Phase::Running);
  in.rate.evidence = RateEvidence::CrossesTransition;
  expect(without_refill(in), "demand_uncertain");
  in.rate = {NAN, NAN, NAN, RateMethod::None, RateEvidence::Collecting};
  expect(without_refill(in), "establishing_estimate");
  in.phase = Phase::Unknown;
  expect(without_refill(in), "source_unavailable");
  in.gallons = 0;
  expect(without_refill(in), "empty", 0);
}

int main() {
  pending_uses_delay_even_after_a_level_correction_and_can_empty_before_start();
  only_running_or_an_expected_start_can_supply_balance();
  a_supported_draw_survives_uncertain_history_without_a_future_refill();
  a_lost_source_clears_native_minutes_and_expiry_cannot_revive_them();
  a_recovered_fill_loses_its_trend_at_the_shutdown_trigger();
  a_direct_draw_needs_off_only_evidence_but_no_production_settings();
  running_residuals_distinguish_balance_from_zero_and_implausible_demand();
  transitions_withhold_consumption_until_the_fit_belongs_to_this_attempt();
  std::puts("Reserve forecast scenarios passed");
}
