#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"
#include "reserve_forecast.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cstdio>

using namespace water_monitor;

// Milliseconds from the rise. Engage at 5 s, stop at 30 s, then flush.
static float pressure(int t, bool impaired) {
  if (impaired && t == 2400) return NAN;
  if (t < 0) return 0;
  if (t < 5000) return 38;
  if (t == 5000) return 28;
  if (t < 30000) return 40;
  if (t == 30000) return 60;
  if (t < 40000) return 25;
  if (t < 41000) return 38;
  return t < 42000 ? 53 : 7;
}

// Check the stored records against each other and the scheduled inputs,
// including the pre-trigger samples. A failed conversion still has a slot.
template<size_t N>
static void compare_trace(const PressureTrace<N> &a, const PressureTrace<N> &b,
                          int origin, int last, bool impaired) {
  assert(a.number == 1 && b.number == 1 && a.complete == b.complete);
  size_t n = 0;
  for (int offset = -2000; offset <= last; offset += 50) {
    const int t = origin + offset;
    if (impaired && t == 2200) continue;
    const float psi = pressure(t, impaired);
    for (auto trace : {&a, &b}) {
      assert(n < trace->count);
      const auto &p = trace->points[n];
      assert(p.offset_ms == offset);
      assert(std::isnan(psi) ? std::isnan(p.psi) : p.psi == psi);
    }
    ++n;
  }
  assert(a.count == n && b.count == n);
}

static void forecasts_leave_timestamped_pressure_bursts_unchanged(bool impaired) {
  PressureLoop off;
  PressureDiagnostics baseline;
  baseline.begin(1, 0);
  CycleFake on;
  TankVolume tank;
  TemplateNumberFake empty{1500}, scale{2.794f};
  tank.restore(empty, scale);
  WaterDemand demand;
  ReserveForecast forecast;
  Entity<float> primary, without;
  Entity<std::string> status, backup_status;
  unsigned evaluations = 0;

  // Fixed simulated time tests acquisition and decision ordering. It
  // cannot measure ADC latency or whether an ESP32 meets a real deadline.
  for (int t = -30000; t <= 50000; t += 50) {
    if (impaired && t == 2200) continue;  // Miss one poll before a separate ADC failure.
    const uint32_t now = t + 30000;
    if (t % 1000 == 0) {
      // Draw 5 gal/min throughout, with 3 gal/min production while filling.
      const double water = 97.5 - (5.0 * t - 3.0 * std::clamp(t - 5000, 0, 25000)) / 60000;
      tank.observe((1500 - water / 0.11) / 1000, now, false);
      on.level = tank.level();
    }
    const float psi = pressure(t, impaired);
    const auto reading = off.update(0.48f + 0.0192f * psi, now);
    baseline.update(off, reading, now);
    on.sample(psi, now - on.now);
    if (forecast.poll(demand, now, on.level, on.cycle.rate_phase(on.diag, now), on.diag.attempt(),
                      on.diag.last_sample_ms(), on.watch.progress(), on.watch.effective_start_gal(),
                      on.result().outcome == RefillOutcome::Interrupted)) {
      forecast.primary().publish(primary, status);
      forecast.without_refill().publish(without, backup_status);
      if (on.pressure.startup().active() || on.pressure.shutdown().active()) ++evaluations;
    }
    assert(on.diag.phase() == baseline.phase() && on.diag.attempt() == baseline.attempt());
    assert(on.pressure.recognition().state == off.recognition().state);
    assert(on.pressure.flush().state == off.flush().state);
    if (t == 0 || t == 30000) {
      assert(primary.valid && std::isfinite(primary.state) && status.state == "at_current_discharge");
      assert(without.valid && std::isnan(without.state) && backup_status.state == "demand_uncertain");
    }
    if (t == 29000) {
      assert(status.state == "at_current_discharge" && backup_status.state == "depleting");
      assert(std::abs(primary.state - on.level.available_gallons / 2) < 0.01);
      assert(std::abs(without.state - on.level.available_gallons / 5) < 0.01);
    }
  }

  assert(evaluations > 0);
  compare_trace(off.startup().trace(), on.pressure.startup().trace(), 0, 14950, impaired);
  compare_trace(off.shutdown().trace(), on.pressure.shutdown().trace(), 30000, 20000, impaired);
  for (auto loop : {&off, &on.pressure}) {
    const auto &s = loop->startup().summary();
    assert(s.valid == (impaired ? 298u : 300u) && s.invalid == (impaired ? 1u : 0u));
    assert(s.max_gap_ms == (impaired ? 100u : 50u) && s.complete == !impaired);
    const auto &r = loop->recognition();
    assert(r.state == StartupRecognition::State::Running);
    assert(r.engagement_ms == 5000 && r.onset_ms == 8000 && r.confirmed_ms == 9000);
    const auto &f = loop->flush();
    assert(f.state == PressureFlush::State::Finished && f.shutdown_ms == 30000);
    assert(f.delay_ms == 10000 && f.confirmation_ms == 11000);
  }
  const auto &s = on.pressure.startup().summary();
  const auto &r = on.pressure.recognition();
  const auto &f = on.pressure.flush();
  std::printf("Host forecasts off/on match (%u burst evaluations): startup %u valid, %u failed, "
              "%u skipped, max gap %u ms; running %d/%d/%d ms, shutdown %u ms, rebound %d/%d ms\n",
              evaluations, s.valid, s.invalid, 300u - s.valid - s.invalid, s.max_gap_ms,
              r.engagement_ms, r.onset_ms, r.confirmed_ms, f.shutdown_ms, f.delay_ms, f.confirmation_ms);
}

int main() {
  forecasts_leave_timestamped_pressure_bursts_unchanged(false);
  forecasts_leave_timestamped_pressure_bursts_unchanged(true);
}
