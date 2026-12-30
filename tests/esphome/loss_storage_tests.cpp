#include "loss_store_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace water_monitor;

constexpr int64_t epoch = 1767225600;  // 2026-01-01 UTC

// Minute zero is the first eligible window end. Inject only confirmed
// candidates here so pressure capture and storage timing vary independently.
struct Monitor {
  LossHistory history;
  LossStoreFake store;
  TankVolume tank;
  std::optional<int64_t> clock = epoch;
  uint64_t now = 0;

  explicit Monitor(LossStoreFake saved = {}) : store(saved) {
    TemplateNumberFake empty{1500}, scale{2.794f};
    tank.restore(empty, scale);
    store.power_cut();
    history.restore(store, tank);
  }

  void at(double minute, double gph = NAN, bool capturing = false) {
    now = static_cast<uint64_t>(minute * 60000);
    std::optional<int64_t> utc;
    if (clock) utc = *clock + static_cast<int64_t>(now / 1000);
    std::optional<LossCandidate> candidate;
    if (std::isfinite(gph)) candidate = LossCandidate{gph, now, 2, 2.794 / 25.4};
    history.update(now, utc, candidate, tank, capturing, store);
  }

  void expect(double rate, double age) const {
    const double elapsed = history.age_minutes(now);
    assert(std::isnan(rate) ? std::isnan(history.gph()) : history.gph() == rate);
    assert(std::isnan(age) ? std::isnan(elapsed) : elapsed == age);
  }

  void after_cut(int minute, double rate, double age) const {
    Monitor reboot(store);
    reboot.clock = epoch + 60 * minute;
    reboot.at(0);
    reboot.expect(rate, age);
  }
};

static void an_hourly_save_includes_the_confirmation_due_on_that_tick() {
  for (double rate : {0.300, 0.0}) {
    Monitor m;
    for (int minute = 0; minute <= 60; minute += 5) {
      m.at(minute, rate);
      m.expect(rate, 0);
      assert(m.store.saves == (minute < 60 ? 1u : 2u));
      m.store.sync();
    }
    m.after_cut(60, rate, 0);
    m.at(120);
    assert(m.store.saves == 2);
  }
}

static void a_pause_keeps_the_latest_confirmation_and_a_reboot_restarts_the_limit() {
  Monitor m;
  m.at(0, 0.300);
  m.store.sync();
  for (int minute = 5; minute <= 55; minute += 5) {
    m.at(minute, 0.350);
    m.expect(0.300, 0);
  }
  assert(m.store.saves == 1);
  m.after_cut(58, 0.300, 58);
  m.at(60);
  m.expect(0.300, 5);
  m.store.sync();
  m.after_cut(60, 0.300, 5);
  m.at(120);
  assert(m.store.saves == 2);

  Monitor reboot(m.store);
  reboot.clock = epoch + 120 * 60;
  const auto saves = reboot.store.saves;
  reboot.at(0);
  reboot.expect(0.300, 65);
  reboot.at(5, 0.300);
  reboot.at(59.5);
  assert(reboot.store.saves == saves);
  reboot.at(60);
  assert(reboot.store.saves == saves + 1);
}

static void a_capture_delays_only_the_write_and_the_next_hour_starts_at_submission() {
  Monitor m;
  m.at(0, 0.300);
  m.store.sync();
  m.at(25, 0, true);
  m.expect(0, 0);
  m.at(26, NAN, true);
  assert(m.store.saves == 1);
  m.after_cut(26, 0.300, 26);
  m.at(27);
  m.expect(0, 2);
  assert(m.store.saves == 2);
  m.after_cut(27, 0.300, 27);
  Monitor torn = m;
  torn.store.torn_write();
  torn.after_cut(27, 0.300, 27);
  m.store.sync();
  m.after_cut(27, 0, 2);
  m.at(30, 0);
  m.at(86);
  assert(m.store.saves == 2);
  m.at(87);
  assert(m.store.saves == 3);
}

static void coincident_changes_and_a_deferred_queue_save_only_the_latest_evidence() {
  Monitor m;
  m.at(0, 0.300);
  m.at(55, 0.300);
  m.at(60, 0.400);
  assert(m.store.saves == 2);
  m.store.sync();
  m.after_cut(60, 0.400, 0);
  m.at(65, 0, true);
  m.at(70, 0.600, true);
  m.at(75, 0.625, true);
  m.expect(0.600, 0);
  assert(m.store.saves == 2);
  m.at(76);
  assert(m.store.saves == 3);
  m.store.sync();
  m.after_cut(76, 0.600, 1);
}

static void delayed_clock_sync_dates_only_same_boot_evidence_under_the_hourly_limit() {
  Monitor m;
  m.clock.reset();
  m.at(0, 0.300);
  m.store.sync();
  m.clock = 1;
  m.at(10);
  m.expect(0.300, 10);
  m.after_cut(15, 0.300, NAN);
  m.clock = epoch;
  m.at(20);
  m.expect(0.300, 20);
  assert(m.store.saves == 1);
  m.at(60);
  assert(m.store.saves == 2);
  m.store.sync();
  Monitor reboot(m.store);
  const auto saves = reboot.store.saves;
  reboot.clock.reset();
  reboot.at(0);
  reboot.expect(0.300, NAN);
  reboot.clock = epoch - 3600;
  reboot.at(1);
  reboot.expect(0.300, NAN);
  reboot.clock = epoch + 3600;
  reboot.at(2);
  reboot.expect(0.300, 62);
  reboot.clock = epoch + 86400;
  reboot.at(3);
  reboot.expect(0.300, 63);
  reboot.at(60);
  assert(reboot.store.saves == saves);
}

static void a_new_confirmation_replaces_a_future_date_after_clock_correction() {
  Monitor m;
  m.clock = epoch + 86400;
  m.at(0, 0.300);
  m.store.sync();
  Monitor reboot(m.store);
  reboot.at(120);
  reboot.expect(0.300, NAN);
  assert(reboot.store.saves == 1);
  reboot.at(125, 0.300);
  reboot.expect(0.300, 0);
  assert(reboot.store.saves == 2);
  reboot.store.sync();
  reboot.after_cut(130, 0.300, 5);
}

static void failed_submissions_retry_after_one_minute_or_a_new_rate() {
  for (bool change : {false, true}) {
    Monitor m;
    m.store.fail_save = true;
    m.at(0, 0.300);
    m.expect(0.300, 0);
    m.store.fail_save = false;
    m.at(0.5, change ? 0 : NAN);
    assert(m.store.saves == (change ? 2u : 1u));
    m.at(1);
    assert(m.store.saves == 2);
    m.store.sync();
    m.after_cut(1, change ? 0 : 0.300, change ? 0 : 1);
  }
}

static void broken_storage_and_changed_geometry_leave_no_usable_evidence() {
  Monitor m;
  m.at(0, 0.300);
  Monitor torn = m;
  torn.store.torn_write();
  torn.after_cut(5, NAN, NAN);
  m.store.sync();
  m.store.fail_load = true;
  m.after_cut(5, NAN, NAN);
  m.store.fail_load = false;
  m.at(10, 0, true);
  TemplateNumberFake empty{1500};
  empty.request(1510, [&](float x) {
    assert(m.tank.edit(empty, TankVolume::Setting::EmptyMm, x));
  });
  m.at(11);
  m.expect(NAN, NAN);
  assert(m.store.saves == 1);
  m.history.restore(m.store, m.tank);
  m.expect(NAN, NAN);
}

int main() {
  an_hourly_save_includes_the_confirmation_due_on_that_tick();
  a_pause_keeps_the_latest_confirmation_and_a_reboot_restarts_the_limit();
  a_capture_delays_only_the_write_and_the_next_hour_starts_at_submission();
  coincident_changes_and_a_deferred_queue_save_only_the_latest_evidence();
  delayed_clock_sync_dates_only_same_boot_evidence_under_the_hourly_limit();
  a_new_confirmation_replaces_a_future_date_after_clock_correction();
  failed_submissions_retry_after_one_minute_or_a_new_rate();
  broken_storage_and_changed_geometry_leave_no_usable_evidence();
  std::puts("Sustained loss storage scenarios passed");
}
