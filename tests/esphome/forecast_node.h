#pragma once

#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"
#include "reserve_forecast.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

// One subscriber to a local ESPHome entity. Normal updates deliver changes.
// A new subscription also reads the current value, including an explicit NaN.
template<typename T>
struct NativeOutput : Entity<T> {
  Entity<T> *client = nullptr;
  void publish_state(T value) {
    Entity<T>::publish_state(value);
    if (client) client->publish_state(value);
  }
  void subscribe(Entity<T> &subscriber) {
    client = &subscriber;
    if (this->has_state()) client->publish_state(this->state);
  }
};

template<template<typename> class Output>
struct ReserveEntities {
  Output<float> defender_time_to_empty, defender_time_to_empty_without_refill;
  Output<std::string> defender_forecast_status, defender_forecast_status_without_refill;

  void expect(const char *primary, double minutes, const char *backup, double without) const {
    const auto check = [](const auto &reason, const auto &time, const char *status, double value) {
      if (!reason.has_state() || !time.has_state() || reason.state != status ||
          !(std::isnan(value) ? std::isnan(time.state) : std::abs(time.state - value) <= 0.01)) {
        std::fprintf(stderr, "Expected %s %.6f min, received %s %.6f min\n",
                     status, value, reason.state.c_str(), time.state);
        assert(false);
      }
    };
    check(defender_forecast_status, defender_time_to_empty, primary, minutes);
    check(defender_forecast_status_without_refill, defender_time_to_empty_without_refill,
          backup, without);
  }
};

// Mirror the tank package at the pressure converter and filtered radar
// boundaries. All settings live on the node, independent of subscriptions.
struct ForecastNode : CycleFake {
  water_monitor::TankVolume tank;
  water_monitor::WaterDemand demand;
  water_monitor::ReserveForecast forecast;
  ReserveEntities<NativeOutput> outputs;
  ReserveEntities<Entity> client;
  bool connected = false;

  ForecastNode() : CycleFake(100, 3) {
    TemplateNumberFake empty{1500}, scale{2.794f}, production{3}, uncertainty{0.30f};
    TemplateNumberFake delay{15}, balance{0.30f}, start_grace{120}, stop_grace{20};
    tank.restore(empty, scale);
    demand.restore(production, uncertainty);
    forecast.delay.restore(delay);
    forecast.balance.restore(balance);
    watch.start_grace.restore(start_grace);
    watch.interruption_grace.restore(stop_grace);
    connect();
    // Require two high reports after the pressure detector establishes idle.
    advance(3000, 0, 100);
    advance(6000, 0, 100);
    assert(watch.progress() == water_monitor::RefillProgress::Clear);
  }

  void connect() {
    // Replay the cache in a different order from normal publication.
    outputs.defender_forecast_status_without_refill.subscribe(client.defender_forecast_status_without_refill);
    outputs.defender_forecast_status.subscribe(client.defender_forecast_status);
    outputs.defender_time_to_empty_without_refill.subscribe(client.defender_time_to_empty_without_refill);
    outputs.defender_time_to_empty.subscribe(client.defender_time_to_empty);
    connected = true;
  }

  void disconnect() {
    outputs.defender_forecast_status_without_refill.client = nullptr;
    outputs.defender_forecast_status.client = nullptr;
    outputs.defender_time_to_empty_without_refill.client = nullptr;
    outputs.defender_time_to_empty.client = nullptr;
    connected = false;
  }

  void step(float psi, std::optional<float> metres = {}, bool starts_series = false) {
    if (metres) tank.observe(*metres, now + 50, starts_series);
    level = tank.level();
    sample(psi);
    if (!forecast.poll(demand, now, level, cycle.rate_phase(diag, now), diag.attempt(),
                       diag.last_sample_ms(), watch.progress(), watch.effective_start_gal(),
                       result().outcome == water_monitor::RefillOutcome::Interrupted)) return;
    const auto &a = forecast.primary(), &b = forecast.without_refill();
    a.publish(outputs.defender_time_to_empty, outputs.defender_forecast_status);
    b.publish(outputs.defender_time_to_empty_without_refill, outputs.defender_forecast_status_without_refill);
    if (connected) client.expect(a.status, a.minutes, b.status, b.minutes);
  }

  static float distance(double gallons) { return (1500 - gallons / 0.11) / 1000; }

  // Supply a filtered level only on the last conversion of the interval.
  void advance(unsigned ms, float psi, std::optional<double> gallons = {}) {
    assert(ms && ms % 50 == 0);
    for (; ms > 50; ms -= 50) step(psi);
    if (gallons) step(psi, distance(*gallons));
    else step(psi);
  }
};
