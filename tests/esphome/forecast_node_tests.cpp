#include "forecast_node.h"
#include "loss_monitor.h"

using namespace water_monitor;

// One filtered report each second, signed q in US gal/min. A full 100 s
// leaves the original high baseline outside the steady fit.
static void slope(ForecastNode &node, float psi, double final_gal, double q, int seconds = 100) {
  for (int t = 1; t <= seconds; ++t)
    node.advance(1000, psi, final_gal + (seconds - t) * q / 60);
  const auto &rate = node.demand.rates().result();
  assert(rate.evidence == RateEvidence::CurrentPhase && std::abs(rate.gpm - q) <= 0.0001);
}

static void start_running(ForecastNode &node) {
  node.advance(5000, 38);
  node.step(28);
  node.advance(10000, 40);
  assert(node.result().sustained);
}

static void exact_radar_thresholds_control_both_empty_forecasts_and_refill_outcomes() {
  ForecastNode empty;
  TemplateNumberFake reference{1385}, scale{2.7888f};
  empty.tank.restore(reference, scale);
  empty.step(NAN, 1.385f);
  assert(empty.level.available_gallons == 0);
  empty.client.expect("empty", 0, "empty", 0);
  empty.step(NAN, std::nextafter(1.385f, 0.f));
  assert(empty.level.available_gallons > 0);
  empty.client.expect("source_unavailable", NAN, "source_unavailable", NAN);

  // At 0.1 gal/mm the inclusive full threshold is 970 mm above empty.
  // A slightly longer air gap is still a real shortfall.
  for (float metres : {0.535f, std::nextafter(0.535f, 1.f)}) {
    ForecastNode node;
    TemplateNumberFake height{1505}, factor{2.54f};
    node.tank.restore(height, factor);
    start_running(node);
    node.step(40, metres);
    node.advance(5950, 40);
    node.step(60, metres);
    if (metres == 0.535f) {
      assert(node.level.available_gallons == 97);
      assert(node.result().outcome == RefillOutcome::Completed);
    } else {
      assert(node.level.available_gallons < 97);
      assert(node.result().outcome == RefillOutcome::Interrupted);
    }
  }
}

static void an_ordinary_draw_changes_assumptions_at_the_first_eligible_start_level() {
  ForecastNode node;
  slope(node, 0, 60, 5);
  node.client.expect("expected_refill", 24, "depleting", 12);
  slope(node, 0, 40, 5, 240);
  // The nearest float distance converts to 40.0000012 gal. Check both
  // sides of the threshold at the sensor's actual float resolution.
  assert(node.level.available_gallons > 40 && node.watch.progress() == RefillProgress::Clear);
  node.client.expect("expected_refill", 20, "depleting", 8);
  node.step(0, std::nextafter(node.distance(40), INFINITY));
  assert(node.level.available_gallons <= 40 && node.level.available_gallons > 39.99998);
  assert(node.watch.progress() == RefillProgress::Pending && node.watch.result().remaining_s == 120);
  node.client.expect("expected_refill", 19.625, "depleting", 8);
}

static void a_verified_refill_after_an_ambiguous_stop_restores_idle_estimates() {
  ForecastNode node;
  start_running(node);
  node.advance(1000, 40, 96.8);
  node.advance(6000, 40, 97.1);
  node.step(60);
  node.advance(3000, 0);
  assert(node.result().outcome == RefillOutcome::Unknown);
  node.advance(1000, 0, 39);
  assert(node.watch.progress() == RefillProgress::Pending);

  start_running(node);
  node.advance(1000, 40, 97.1);
  node.advance(6000, 40, 97.4);
  node.step(60);
  node.advance(3000, 0);
  assert(node.result().outcome == RefillOutcome::Completed);
  assert(node.watch.progress() == RefillProgress::Clear);
  LossMonitor loss;
  Entity<bool> active;
  Entity<float> minutes;
  for (int ms = 0; ms <= 300000; ms += 50) {
    if (ms % 60000 == 0) node.step(0, node.distance(97.4));
    else node.step(0);
    loss.update(node.now, node.level, node.diag, node.cycle, node.watch);
  }
  loss.publish(active, minutes);
  assert(active.state && minutes.state == 5);
  slope(node, 0, 90, 5);
  assert(std::abs(node.demand.result().gpm - 5) < 0.0001);
  node.client.expect("expected_refill", 30, "depleting", 18);
}

static void current_loss_and_the_household_draw_diverge_during_production() {
  for (double q : {2., -1.}) {
    ForecastNode node;
    start_running(node);
    slope(node, 40, 60, q);
    if (q > 0) node.client.expect("at_current_discharge", 30, "depleting", 12);
    else node.client.expect("no_projected_depletion", NAN, "depleting", 30);
  }
}

static void an_overdue_low_return_supports_both_clocks_but_a_flush_only_supports_net_loss() {
  ForecastNode failed;
  failed.step(38);
  failed.advance(3200, 38);
  failed.step(7);
  assert(failed.watch.result().remaining_s == 20);
  slope(failed, 7, 60, 5);
  assert(failed.cycle.off() && failed.watch.progress() == RefillProgress::Overdue);
  failed.client.expect("at_current_discharge", 12, "depleting", 12);

  ForecastNode flush;
  start_running(flush);
  flush.advance(1000, 40, 97.1);
  flush.advance(6000, 40, 97.5);
  flush.step(60);
  assert(flush.result().outcome == RefillOutcome::Completed);
  flush.advance(9950, 25);
  flush.step(38);
  flush.advance(1000, 53);
  slope(flush, 53, 96, 3, 30);
  assert(flush.result().state == OperatingState::Flushing);
  flush.client.expect("at_current_discharge", 32, "demand_uncertain", NAN);
}

static void unchanged_level_loss_of_pressure_and_empty_have_distinct_native_results() {
  ForecastNode node;
  slope(node, 0, 60, 5);
  node.advance(7000, 0, 60);
  assert(node.demand.rates().result().age_s == 7);
  node.client.expect("expected_refill", 24, "depleting", 12);
  node.step(NAN);
  assert(node.demand.rates().result().gpm == 5);
  node.client.expect("source_unavailable", NAN, "source_unavailable", NAN);
  node.advance(2050, 0);
  node.client.expect("at_current_discharge", 12, "demand_uncertain", NAN);
  node.advance(30000, 0, 60);
  node.client.expect("no_recent_level_change", NAN, "no_recent_level_change", NAN);
  node.step(0, NAN);
  node.client.expect("source_unavailable", NAN, "source_unavailable", NAN);
  node.step(NAN, node.distance(0));
  node.client.expect("empty", 0, "empty", 0);
  node.step(NAN, node.distance(-1));
  node.client.expect("empty", 0, "empty", 0);
}

static void same_readings(const ForecastNode &a, const ForecastNode &b) {
  assert(a.now == b.now);
  const auto &view = a.client;
  b.client.expect(view.defender_forecast_status.state.c_str(), view.defender_time_to_empty.state,
                  view.defender_forecast_status_without_refill.state.c_str(),
                  view.defender_time_to_empty_without_refill.state);
}

static void reconnect_reads_the_missed_retry_and_then_the_change_to_net_filling() {
  ForecastNode online, offline;
  for (auto node : {&online, &offline}) slope(*node, 0, 61.2, 4);
  same_readings(online, offline);
  offline.disconnect();

  // Draw 4 gal/min through a failed start and retry. After engagement,
  // the same draw costs only 1 gal/min of reserve. At +65 s use drops
  // to 2 gal/min, so the tank gains 1 gal/min.
  for (int ms = 0; ms <= 160000; ms += 50) {
    const float psi = ms < 3200 ? 38 : ms < 18000 ? 7 : ms < 23000 ? 38 : ms == 23000 ? 28 : 40;
    const double gallons = 61.2 - (4. * std::min(ms, 23000) + std::max(ms - 23000, 0)
                                    - 2 * std::max(ms - 65000, 0)) / 60000;
    for (auto node : {&online, &offline}) {
      if (ms % 1000 == 0) node->step(psi, node->distance(gallons));
      else node->step(psi);
    }
    if (ms == 3200) {
      assert(online.result().state == OperatingState::Fault);
      online.client.expect("at_current_discharge", gallons / 4, "demand_uncertain", NAN);
    }
    if (ms == 18000) {
      assert(offline.diag.attempt() == 2 && offline.result().state == OperatingState::Starting);
      assert(offline.demand.rates().result().evidence == RateEvidence::CrossesTransition);
      offline.client.expect("expected_refill", 45.3, "depleting", 15.3);
      offline.connect();
      offline.client.expect("at_current_discharge", 15, "demand_uncertain", NAN);
    }
    if (ms == 30000) {
      // Seven seconds of production have already shifted the fitted rate.
      // It is still a mixed interval, so it can only support net loss.
      const auto &mixed = online.demand.rates().result();
      assert(mixed.evidence == RateEvidence::CrossesTransition && mixed.gpm > 3 && mixed.gpm < 4);
      online.client.expect("at_current_discharge", gallons / mixed.gpm, "demand_uncertain", NAN);
    }
    if (ms == 65000) {
      online.client.expect("at_current_discharge", gallons, "depleting", gallons / 4);
      offline.disconnect();
    }
    if (ms == 135000) {
      offline.connect();
      // The 90 s steady fit can still contain some of the previous draw.
      assert(online.client.defender_forecast_status.state == "no_projected_depletion");
      assert(std::abs(online.client.defender_time_to_empty_without_refill.state - gallons / 2)
             < 0.15 * gallons / 2);
    }
    if (ms == 160000) offline.client.expect("no_projected_depletion", NAN, "depleting", gallons / 2);
    if (offline.connected) same_readings(online, offline);
  }
}

int main() {
  exact_radar_thresholds_control_both_empty_forecasts_and_refill_outcomes();
  an_ordinary_draw_changes_assumptions_at_the_first_eligible_start_level();
  a_verified_refill_after_an_ambiguous_stop_restores_idle_estimates();
  current_loss_and_the_household_draw_diverge_during_production();
  an_overdue_low_return_supports_both_clocks_but_a_flush_only_supports_net_loss();
  unchanged_level_loss_of_pressure_and_empty_have_distinct_native_results();
  reconnect_reads_the_missed_retry_and_then_the_change_to_net_filling();
  std::puts("Standalone reserve examples and reconnect passed");
}
