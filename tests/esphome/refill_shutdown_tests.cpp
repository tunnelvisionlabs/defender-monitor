#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"
#include "refill_store_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;
using Outcome = RefillOutcome;

enum Fill { Normal, Boot, Gap };
enum Order { Together, RadarFirst, PressureFirst, LaterLoop, Missing, Late, LateTogether };

struct Series {
  double trend, final;
  Outcome tied, missing;
};

// At 3 gal/min the preceding reports are 0.15 gal apart. Full requires
// two readings at or above 97 gal separated by at least six seconds.
constexpr Series high_pair{97.6, 97.6, Outcome::Completed, Outcome::Completed};
constexpr Series second_high{97.35, 97.35, Outcome::Completed, Outcome::Unknown};
constexpr Series first_high{97, 97, Outcome::Unknown, Outcome::Interrupted};
constexpr Series below_full{96.85, 96.85, Outcome::Interrupted, Outcome::Interrupted};
constexpr Series falling{97.2, 96.95, Outcome::Interrupted, Outcome::Unknown};

struct Monitor {
  CycleFake f;
  RefillHistory history;
  RefillStoreFake store;
  Entity<bool> requested, overdue;
  Entity<std::string> state, outcome, reason;
  Entity<float> seconds;
  static constexpr RefillCalibration calibration{1600, 25400, 1000, 30};
  static constexpr int64_t epoch = 1767225600;

  Monitor() { history.restore(store, calibration); }

  void save() {
    history.update(f.now, epoch + f.now / 1000, f.cycle, f.watch, f.pressure, calibration, store);
  }

  // Inspect each callback order as a client and the persistence layer
  // would. Even a brief false alarm or provisional save matters.
  void publish(bool pending = false) {
    f.cycle.publish(state, outcome);
    f.watch.publish(requested, overdue, reason, seconds);
    save();
    assert(!overdue.valid || !overdue.state);
    if (pending) {
      assert(!f.result().endpoint_ms && !history.utc() && !store.saves);
      assert(outcome.state != "completed" && outcome.state != "interrupted");
      assert(reason.state != "stopped_before_full");
    }
  }

  uint64_t stop(float psi, double gallons, Order order, bool new_series = false) {
    const auto at = f.now + 50;
    auto report = [&](int offset) {
      if (new_series) ++f.level.series;
      f.observe(gallons, offset);
    };
    if (order == Together || order == LateTogether) {
      if (new_series) ++f.level.series;
      f.sample(psi, 50, gallons, order == Together ? 0 : 1);
    } else if (order == RadarFirst) {
      report(50);
      publish(true);
      f.sample(psi, 0);
    } else {
      f.sample(psi);
      publish(true);
      if (order == PressureFirst) report(0);
      if (order == LaterLoop) {
        f.now += 16;
        report(-16);  // The observation itself still coincided with the trigger.
      }
      if (order == Late) report(1);
    }
    publish();
    if (f.now == at) {
      ++f.now;
      f.update();
      publish();
    }
    return at;
  }
};

static void established_stop(Fill fill, bool surge, Order order, Series s,
                             double initial = 94, bool new_series = false) {
  Monitor m;
  auto &f = m.f;
  if (fill == Boot) f.sample(40);
  else {
    f.idle();
    f.observe(initial);
    f.start();
    f.engage();
    f.run();
    if (fill == Gap) f.sample(NAN);
  }
  for (int i = 12; i > 0; --i) {
    f.observe(s.trend - 0.15 * i);
    if (i > 1) f.hold(40, 3000);
  }
  assert(f.result().state == OperatingState::Running && f.result().recovered == (fill != Normal));
  // A normal direct stop needs the low dwell. A recovered fill ends
  // on the first direct low. Both put the last report at -3 seconds.
  if (!surge && fill == Normal) {
    f.hold(40, 950);
    f.hold(7, 2000);
  } else f.hold(40, 2950);
  assert(!f.result().endpoint_ms);
  const auto trigger = m.stop(surge ? 56 : 7, s.final, order, new_series);
  const auto expected = order <= LaterLoop ? s.tied : s.missing;
  if (new_series) {
    assert(!m.history.utc() && !m.store.saves && f.result().outcome != Outcome::Completed);
  } else {
    assert(f.result().endpoint_ms == trigger && f.result().outcome == expected);
  }
  if (surge) {
    f.hold(25, trigger + 3000 - f.now);
    f.sample(7);
    m.publish();
  }
  const double remaining = f.watch.result().remaining_s;
  f.hold(7, 21000);
  m.save();
  m.store.sync();
  if (new_series) {
    assert(f.result().outcome != Outcome::Completed && !m.history.utc() && !m.store.saves);
    return;
  }
  const bool full = expected == Outcome::Completed, shortfall = expected == Outcome::Interrupted;
  const auto &watch = f.watch.result();
  assert(f.result().endpoint_ms == trigger && f.result().outcome == expected);
  assert(watch.requested == !full && watch.overdue == shortfall);
  assert(watch.reason == (shortfall ? RefillReason::StoppedBeforeFull : RefillReason::None));
  assert(shortfall ? remaining == 20 : std::isnan(remaining));
  assert(m.store.saves == unsigned(full) && m.store.durable.has_value() == full);
  assert(m.history.utc().has_value() == full);
  if (full) assert(m.store.durable->utc == Monitor::epoch + trigger / 1000);
}

static void completion_at_expiry_never_publishes_an_alarm(Order order) {
  Monitor m;
  auto &f = m.f;
  f.idle();
  f.observe(97);
  f.hold(0, 5950);
  f.sample(0, 50, 97);
  f.sample(0, 50, 40);
  f.hold(0, 60000);
  f.observe(40);
  f.hold(0, 44950);
  f.start();
  f.engage();
  f.observe(97);
  f.hold(40, 9950);
  assert(f.result().sustained && f.watch.result().remaining_s == 1);
  m.publish();
  const auto at = m.stop(60, 97, order);
  assert(f.result().endpoint_ms == at && f.result().outcome == Outcome::Completed);
  assert(m.requested.valid && !m.requested.state && m.overdue.valid && !m.overdue.state);
}

static void boot_fill(CycleFake &f, double last) {
  f.sample(40);
  for (int i = 7; i >= 0; --i) {
    f.observe(last - 0.15 * i);
    f.hold(40, i == 0 ? 2950 : 3000);
  }
  assert(f.result().recovered && !f.result().endpoint_ms);
}

static void a_radar_break_before_recovery_preserves_the_alarm() {
  CycleFake f;
  f.idle();
  f.observe(40);
  f.hold(0, 120000);
  f.start();
  f.engage();
  f.hold(40, 9950);
  assert(f.watch.result().overdue == true && f.result().sustained);
  ++f.level.series;
  f.observe(60, 20);
  f.sample(40, 30);  // Exactly 15 s after the rise, but with a new series.
  assert(f.watch.result().overdue == true && f.watch.result().reason == RefillReason::FailedToStart);
  f.hold(40, 15000);
  assert(f.watch.result().overdue == false);
}

static void direct_low_starts_grace_and_retry_dwell_at_the_conversion() {
  for (bool retry : {false, true}) {
    CycleFake f;
    boot_fill(f, 96.7);
    f.sample(7);
    const auto stop = f.now;
    TemplateNumberFake edited{60};
    f.watch.interruption_grace.restore(edited);
    f.update();
    if (retry) {
      f.now += 16;
      f.observe(96.85, -16);  // Tied low before the next conversion.
      f.sample(7, 34);
    } else {
      f.sample(7, 50, 96.85, -50);  // Tied low with the next conversion.
    }
    assert(f.result().endpoint_ms == stop && f.watch.result().remaining_s == 20);
    if (retry) {
      f.hold(7, 1950);
      f.start();
      assert(f.diag.attempt() == 1);
    } else {
      f.hold(7, 19900);
      assert(f.watch.result().remaining_s == 1);
      f.sample(7);
      assert(f.now == stop + 20000 && f.watch.result().overdue == true);
    }
  }
}

static void a_gap_after_the_surge_cannot_supply_the_missing_low() {
  for (bool interrupted : {true, false}) {
    CycleFake f;
    boot_fill(f, interrupted ? 96.85 : 97);
    f.sample(56);
    const auto stop = f.now;
    f.sample(NAN);
    f.sample(0);
    assert(f.result().endpoint_ms == stop && f.cycle.off());
    const auto &w = f.watch.result();
    assert(w.requested == true && w.overdue == false);
    if (interrupted) assert(w.reason == RefillReason::AwaitingStart && w.remaining_s == 120);
    else assert(w.reason == RefillReason::None && std::isnan(w.remaining_s));
  }
}

static void a_later_recalibration_cannot_relabel_a_completed_fill() {
  Monitor m;
  auto &f = m.f;
  boot_fill(f, 97.6);
  f.sample(7);
  m.publish(true);
  auto changed = Monitor::calibration;
  ++changed.empty_mm;
  ++f.now;
  ++f.level.revision;
  ++f.level.series;
  f.level.available_gallons += f.level.gallons_per_mm;
  f.update();  // Recalculation keeps the original radar timestamp.
  m.history.update(f.now, Monitor::epoch, f.cycle, f.watch, f.pressure, changed, m.store);
  m.store.sync();
  assert(m.store.durable && m.store.durable->calibration == Monitor::calibration);
}

int main() {
  for (auto fill : {Normal, Boot, Gap}) {
    for (auto order : {Together, RadarFirst, PressureFirst})
      for (auto s : {high_pair, second_high, first_high, below_full})
        established_stop(fill, true, order, s, s.trend - 2.55);
    for (bool surge : {true, false}) {
      for (auto order : {Together, RadarFirst, PressureFirst, LaterLoop, Missing, Late, LateTogether}) {
        for (auto s : {second_high, first_high, falling}) established_stop(fill, surge, order, s);
        if (order <= LaterLoop) established_stop(fill, surge, order, high_pair, 94, true);
      }
    }
  }
  for (auto order : {Together, RadarFirst, PressureFirst, LaterLoop})
    completion_at_expiry_never_publishes_an_alarm(order);
  a_radar_break_before_recovery_preserves_the_alarm();
  direct_low_starts_grace_and_retry_dwell_at_the_conversion();
  a_gap_after_the_surge_cannot_supply_the_missing_low();
  a_later_recalibration_cannot_relabel_a_completed_fill();
  std::puts("Established refill shutdown scenarios passed");
}
