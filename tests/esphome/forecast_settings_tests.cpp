#include "reserve_forecast.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace water_monitor;

static void edit(CalibrationNumber &field, TemplateNumberFake &number, float value) {
  number.request(value, [&](float x) { field.edit(number, x); });
}

static void settings_restore_defaults_and_keep_the_last_valid_edit_across_reboot() {
  ReserveForecast forecast, reboot;
  auto check = [](CalibrationNumber &field, CalibrationNumber &restored, double initial,
                  float maximum, float off_step, double saved) {
    TemplateNumberFake number{off_step};
    field.restore(number);
    assert(field.value() == initial && number.state == static_cast<float>(initial));
    for (float value : {0.f, maximum}) {
      edit(field, number, value);
      assert(field.value() == value && number.state == value && number.saved == value);
    }
    for (float value : {-1.f, maximum + 1, off_step, NAN, INFINITY}) {
      edit(field, number, value);
      assert(field.value() == maximum && number.state == maximum && number.saved == maximum);
    }
    // Rejection must not disable persistence of the next accepted value.
    edit(field, number, static_cast<float>(saved));
    edit(field, number, off_step);
    number.setup();
    restored.restore(number);
    assert(field.value() == saved && restored.value() == saved);
  };
  check(forecast.delay, reboot.delay, 15, 600, 1.5f, 29);
  check(forecast.balance, reboot.balance, 0.30, 1, 0.03f, 0.35);
}

static void edits_recalculate_a_pending_forecast_without_renewing_the_fit() {
  ReserveForecast forecast;
  WaterDemand demand;
  TemplateNumberFake delay{15}, balance{0.30f}, production{3};
  forecast.delay.restore(delay);
  forecast.balance.restore(balance);
  TankLevel level;
  auto poll = [&](uint64_t now) {
    const auto progress = level.available_gallons > 40 ?
        RefillProgress::Clear : RefillProgress::Pending;
    return forecast.poll(demand, now, level, RatePhase::Off, 0, now, progress, 40);
  };
  auto expect = [&](const char *status, double minutes = NAN) {
    const auto &result = forecast.primary();
    assert(std::strcmp(result.status, status) == 0);
    assert(std::isnan(minutes) ? std::isnan(result.minutes) :
                                std::fabs(result.minutes - minutes) < 0.001);
  };

  // Draw 5 gal/min until reaching 40 gal at 21 s. Only the timer advances
  // after that. The assumed delay stays relative to each evaluation.
  for (int s = 1; s <= 30; ++s) {
    if (s == 1 || s == 11 || s == 21) {
      level.available_gallons = 40 + (21 - s) / 12.0;
      level.observed_at_ms = s * 1000;
    }
    poll(s * 1000);
    if (s >= 21) expect("expected_refill", 19.625);
  }
  edit(forecast.delay, delay, 0);
  assert(poll(30000));
  expect("expected_refill", 20);
  edit(forecast.delay, delay, 480);
  assert(poll(30000));
  expect("at_current_discharge", 8);
  edit(forecast.delay, delay, 15);
  assert(poll(30000));
  expect("expected_refill", 19.625);

  production.request(4.75f, [&](float x) {
    demand.edit(production, WaterDemand::Setting::Production, x);
  });
  assert(poll(30000));
  expect("approximately_balanced");
  edit(forecast.balance, balance, 0.20f);
  assert(poll(30000));
  expect("expected_refill", 155.25);
  assert(demand.rates().result().age_s == 9);
  for (int s = 31; s <= 51; ++s) poll(s * 1000);
  expect("expected_refill", 155.25);
  poll(52000);
  expect("establishing_estimate");
  edit(forecast.balance, balance, 1);
  poll(52000);
  expect("establishing_estimate");
}

int main() {
  settings_restore_defaults_and_keep_the_last_valid_edit_across_reboot();
  edits_recalculate_a_pending_forecast_without_renewing_the_fit();
  std::puts("Forecast settings scenarios passed");
}
