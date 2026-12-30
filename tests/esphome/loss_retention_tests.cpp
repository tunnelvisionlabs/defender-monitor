#include "loss_monitor.h"
#include "loss_store_fake.h"
#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

struct Installation : CycleFake {
  TankVolume tank;
  LossMonitor monitor;
  LossHistory history;
  LossStoreFake &store;
  std::optional<int64_t> boot_utc = 1767225600;
  Entity<bool> active;
  Entity<float> window, rate, age;

  explicit Installation(LossStoreFake &storage, float empty_mm = 1500, float gallons_per_inch = 2.794f)
      : CycleFake(80, 3), store(storage) {
    TemplateNumberFake empty{empty_mm}, scale{gallons_per_inch};
    tank.restore(empty, scale);
    history.restore(store, tank);
  }

  // One filtered distance at the end of the interval. Pressure and both
  // pairs of local entities continue updating even with no client.
  void advance(unsigned ms, float psi, std::optional<double> gallons = {}) {
    std::optional<float> metres;
    if (gallons) metres = (tank.empty_mm() - *gallons / tank.level().gallons_per_mm) / 1000;
    advance_radar(ms, psi, metres);
  }

  void advance_radar(unsigned ms, float psi, std::optional<float> metres) {
    assert(ms && ms % 50 == 0);
    for (; ms; ms -= 50) {
      if (ms == 50 && metres) {
        tank.observe(*metres, now + 50, false);
        level = tank.level();
      }
      sample(psi);
      const auto candidate = monitor.update(now, level, diag, cycle, watch);
      monitor.publish(active, window);
      std::optional<int64_t> utc;
      if (boot_utc) utc = *boot_utc + static_cast<int64_t>(now / 1000);
      const bool capture = pressure.startup().active() || pressure.shutdown().active();
      history.update(now, utc, candidate, tank, capture, store);
      history.publish(now, rate, age);
    }
  }

  void baseline() {
    advance(3000, 0, 80);
    advance(6000, 0, 80);
    assert(watch.progress() == RefillProgress::Clear);
  }

  void minutes(int count, double gallons) {
    while (count--) advance(60000, 0, gallons);
  }

  void refill() {
    advance(5000, 38);
    advance(50, 28);
    advance(14950, 40, 66);
    assert(result().sustained && watch.result().requested == true);
  }

  void expect(float span, float gph = NAN, float elapsed = NAN) const {
    assert(active.valid && active.state == (span > 0));
    assert(window.valid && window.state == span);
    assert(rate.valid && (std::isnan(gph) ? std::isnan(rate.state) : rate.state == gph));
    assert(age.valid && (std::isnan(elapsed) ? std::isnan(age.state) : age.state == elapsed));
  }
};

static void a_draw_and_refill_hold_only_confirmed_loss_and_never_refresh_age() {
  for (bool confirmed : {true, false}) {
    LossStoreFake store;
    Installation m(store);
    m.baseline();
    for (int minute = 1; minute <= 120; ++minute) {
      // A lone step leaves the comparison installation without a result.
      const double v = confirmed ? 80 - 0.005 * minute : minute < 60 ? 80 : 79.7;
      m.minutes(1, v);
      if (minute == 115) m.expect(115);
    }
    auto check = [&](float span, float age) {
      if (confirmed) m.expect(span, 0.300f, age);
      else m.expect(span);
    };
    check(120, 0);
    // Interrupt just after confirmation so minute 125 cannot reconfirm.
    m.advance(50, 0, NAN);
    m.advance(59900, 0);
    check(0, 0);
    m.advance(50, 0, confirmed ? 79.4 : 79.7);
    check(0, 1);
    m.minutes(8, 79.4);
    check(5, 9);
    m.minutes(1, 65);  // Draw at minute 130.
    check(0, 10);
    m.minutes(14, 65);
    check(10, 24);
    m.advance(40000, 0);
    m.refill();  // Minute 145.
    check(0, 25);
    assert(store.saves == (confirmed ? 1u : 0u));
    if (!confirmed) {
      store.power_cut();
      Installation reboot(store);
      reboot.baseline();
      reboot.expect(0);
    }
  }
}

static void a_confirmed_zero_survives_refill_restart_and_an_isolated_step() {
  LossStoreFake store;
  Installation m(store);
  m.baseline();
  for (int minute = 1; minute <= 125; ++minute) {
    m.minutes(1, 80 - 0.005 * minute);
    if (minute == 124) m.expect(120, 0.300f, 4);
  }
  m.expect(125, 0.300f, 0);  // Same rate, fresh confirmation.
  m.advance(50, 0, 78);
  m.minutes(119, 78);
  m.expect(115, 0.300f, 119);
  m.minutes(1, 78);
  m.expect(120, 0, 0);
  const auto confirmed_at = *m.boot_utc + static_cast<int64_t>(m.now / 1000);
  store.sync();
  m.advance(40000, 0, 65);
  m.refill();
  m.expect(0, 0, 1);
  store.power_cut();

  Installation reboot(store);
  reboot.boot_utc.reset();
  reboot.baseline();
  reboot.expect(0, 0, NAN);
  reboot.boot_utc = confirmed_at + 600;
  reboot.advance(50, 0);
  reboot.expect(0, 0, 10);
  reboot.advance(59950, 0, 80);  // Keep reports aligned to the five-minute snapshots.
  reboot.minutes(58, 80);
  reboot.minutes(61, 79.7);  // One drop at minute 60 cannot resurrect the old rate.
  reboot.expect(120, 0, 130);
  reboot.minutes(5, 79.55);
  // The two steps support a new regression over all 26 snapshots.
  reboot.expect(125, 0.222f, 0);
}

static void a_quiet_tail_within_one_radar_increment_replaces_a_held_loss_with_zero() {
  for (int spread : {1, 2}) {
    LossStoreFake store;
    Installation m(store, 1129, 2.7888f);
    m.advance_radar(3000, 0, 0.401f);
    m.advance_radar(6000, 0, 0.401f);
    for (int minute = 1; minute <= 120; ++minute)
      m.advance_radar(60000, 0, (401 + minute / 20) / 1000.0f);
    m.expect(120, 0.326f, 0);

    // A draw starts a new window. At 421 and 422 mm the five-decimal
    // snapshots differ by 0.10980 gal, just above the exact one-mm volume.
    m.advance_radar(50, 0, 0.421f);
    m.expect(0, 0.326f, 0);
    for (int minute = 1; minute <= 120; ++minute) {
      const int mm = (minute / 5) % 2 ? 421 + spread : 421;
      m.advance_radar(60000, 0, mm / 1000.0f);
      if (minute == 119) m.expect(115, 0.326f, 119);
    }
    if (spread == 1) m.expect(120, 0, 0);
    else m.expect(120, 0.326f, 120);
  }
}

int main() {
  a_draw_and_refill_hold_only_confirmed_loss_and_never_refresh_age();
  a_confirmed_zero_survives_refill_restart_and_an_isolated_step();
  a_quiet_tail_within_one_radar_increment_replaces_a_held_loss_with_zero();
  std::puts("Sustained loss retention scenarios passed");
}
