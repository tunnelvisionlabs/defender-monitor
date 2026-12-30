#include "monitor_entity_fake.h"
#include "reserve_forecast.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;
using Phase = RatePhase;

struct Duration {
  Entity<float> minutes;
  Entity<std::string> status;

  void expect(const char *reason, double value = NAN) const {
    assert(minutes.valid && status.valid && status.state == reason);
    assert(std::isnan(value) ? std::isnan(minutes.state) : std::abs(minutes.state - value) <= 0.001);
  }
};

struct Monitor {
  WaterDemand demand;
  ReserveForecast forecast;
  TankLevel level;
  uint32_t attempt = 0;
  TemplateNumberFake production{3}, uncertainty{0.30f}, balance{0.30f};
  Duration primary, without;

  Monitor() {
    demand.restore(production, uncertainty);
    forecast.balance.restore(balance);
  }

  void poll(uint64_t seconds, Phase phase, std::optional<double> gallons = {}) {
    const auto now = seconds * 1000;
    if (phase == Phase::Starting || phase == Phase::Engaged) attempt = 1;
    if (gallons) {
      level.observed_at_ms = now;
      level.available_gallons = *gallons;
    }
    const bool off = phase == Phase::Off;
    const auto progress = off ? RefillProgress::Clear : RefillProgress::Unverified;
    assert(forecast.poll(demand, now, level, phase, attempt, now, progress, 40));
    forecast.primary().publish(primary.minutes, primary.status);
    forecast.without_refill().publish(without.minutes, without.status);
  }

  void running(double q) {
    poll(0, Phase::Engaged, 60 + q / 3);
    poll(10, Phase::Running, 60 + q / 6);
    poll(20, Phase::Running, 60);
    poll(24, Phase::Running);
    assert(demand.rates().result().gpm == q);
  }

  void edit(WaterDemand::Setting setting, float value) {
    auto &number = setting == WaterDemand::Setting::Production ? production : uncertainty;
    number.request(value, [&](float x) { demand.edit(number, setting, x); });
    poll(24, Phase::Running);
  }

  void edit_balance(float value) {
    balance.request(value, [&](float x) { forecast.balance.edit(balance, x); });
    poll(24, Phase::Running);
  }
};

static void a_rising_tank_can_have_a_finite_duration_after_a_balance_edit() {
  Monitor m;
  m.running(-2.80);
  assert(m.demand.result().gpm == 0 && m.demand.result().inferred_gpm == 0.20);
  m.without.expect("approximately_balanced");
  m.edit(WaterDemand::Setting::Uncertainty, 0.10f);
  assert(m.demand.result().gpm == 0.20);
  m.without.expect("approximately_balanced");
  m.edit_balance(0.10f);
  m.primary.expect("no_projected_depletion");
  m.without.expect("depleting", 300);
  m.edit(WaterDemand::Setting::Production, 2.80f);
  m.without.expect("no_projected_depletion");
  m.edit(WaterDemand::Setting::Production, 3.80f);
  m.without.expect("depleting", 60);
  assert(m.demand.rates().result().age_s == 4 && m.demand.rates().result().span_s == 20);
}

static void a_wider_balance_band_cannot_validate_implausible_demand() {
  Monitor m;
  m.running(-3.11);
  assert(m.demand.result().gpm == 0 && m.demand.result().inferred_gpm == -0.11);
  m.without.expect("approximately_balanced");
  m.edit(WaterDemand::Setting::Uncertainty, 0.10f);
  assert(std::isnan(m.demand.result().gpm));
  m.without.expect("demand_uncertain");
  m.edit_balance(1);
  m.without.expect("demand_uncertain");
  m.edit(WaterDemand::Setting::Uncertainty, 0.15f);
  m.without.expect("approximately_balanced");
}

static void mixed_intervals_clear_only_the_unsupported_duration_on_reconnect() {
  Monitor m;
  // A 1 gal/min measured loss continues across startup. Consumption
  // becomes 4 gal/min once a new fit starts at engagement.
  for (int s : {0, 10, 20}) m.poll(s, Phase::Off, 60 + (20 - s) / 60.);
  m.without.expect("depleting", 60);
  m.poll(21, Phase::Starting);
  m.primary.expect("at_current_discharge", 60);
  m.without.expect("demand_uncertain");
  m.poll(26, Phase::Engaged, 59.9);
  m.poll(30, Phase::Running);
  assert(m.demand.rates().result().evidence == RateEvidence::CrossesTransition);
  m.without.expect("demand_uncertain");
  m.poll(36, Phase::Running, 59.9 - 1 / 6.);
  m.poll(46, Phase::Running, 59.9 - 1 / 3.);
  m.without.expect("depleting", 14.891667);

  // No client during shutdown or flush. Reconnect reads the cached
  // states without another level report or another publication.
  m.poll(47, Phase::Shutdown);
  m.poll(58, Phase::Shutdown);
  m.primary.expect("at_current_discharge", 59.566667);
  m.without.expect("demand_uncertain");
  m.poll(59, Phase::Unknown);
  m.primary.expect("source_unavailable");
  m.without.expect("source_unavailable");
  m.poll(60, Phase::Off, 59 + 1 / 3.);
  m.without.expect("demand_uncertain");
  m.poll(70, Phase::Off, 59 + 1 / 6.);
  m.poll(80, Phase::Off, 59);
  m.without.expect("depleting", 59);
}

int main() {
  a_rising_tank_can_have_a_finite_duration_after_a_balance_edit();
  a_wider_balance_band_cannot_validate_implausible_demand();
  mixed_intervals_clear_only_the_unsupported_duration_on_reconnect();
  std::puts("Forecast demand scenarios passed");
}
