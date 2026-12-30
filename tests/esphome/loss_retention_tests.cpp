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

  explicit Installation(LossStoreFake &storage) : CycleFake(80, 3), store(storage) {
    TemplateNumberFake empty{1500}, scale{2.794f};
    tank.restore(empty, scale);
    history.restore(store, tank);
  }

  // One filtered distance at the end of the interval. Pressure and both
  // pairs of local entities continue updating even with no client.
  void advance(unsigned ms, float psi, std::optional<double> gallons = {}) {
    assert(ms && ms % 50 == 0);
    for (; ms; ms -= 50) {
      if (ms == 50 && gallons) {
        tank.observe((1500 - *gallons / 0.11) / 1000, now + 50, false);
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

int main() {
  a_draw_and_refill_hold_only_confirmed_loss_and_never_refresh_age();
  a_confirmed_zero_survives_refill_restart_and_an_isolated_step();
  std::puts("Sustained loss retention scenarios passed");
}
