#include "refill_cycle_fake.h"
#include "refill_store_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

constexpr RefillCalibration calibration{1600, 25400, 1000, 30};
constexpr int64_t epoch = 1767225600;  // 2026-01-01 UTC

struct Monitor {
  CycleFake f;
  RefillHistory history;
  RefillStoreFake store;
  std::optional<int64_t> boot_utc = epoch;

  explicit Monitor(std::optional<RefillRecord> durable = {}, bool read_error = false) {
    store.durable = durable;
    store.fail_load = read_error;
    history.restore(store, calibration);
  }

  // Evaluate storage eligibility on every sampler pass, including the
  // exact conversions opening and closing each capture.
  void advance(unsigned ms, float psi, std::optional<double> gallons = {}) {
    assert(ms % 50 == 0);
    for (; ms; ms -= 50) {
      f.sample(psi, 50, ms == 50 ? gallons : std::nullopt);
      std::optional<int64_t> utc;
      if (boot_utc) utc = *boot_utc + static_cast<int64_t>(f.now / 1000);
      history.update(f.now, utc, f.cycle, f.watch, f.pressure, calibration, store);
    }
  }

  // Fourteen seconds in all. Shutdown at +11 s from the rise overlaps
  // the last four seconds of startup recording.
  void complete() {
    advance(2950, 0, 40);
    assert(f.watch.result().requested == true);
    advance(5000, 38);
    advance(50, 28, 97);
    advance(5950, 40);
    advance(50, 60, 97.2);
    assert(f.result().outcome == RefillOutcome::Completed && f.result().endpoint_ms == f.now);
    assert(f.watch.result().requested == false && history.status() == RecoveryStatus::Live);
    assert(f.pressure.startup().active() && f.pressure.shutdown().active());
  }
};

static RefillRecord prior_completion() {
  Monitor prior;
  prior.boot_utc = epoch - 86400;
  prior.complete();
  prior.advance(20000, 0);
  prior.store.sync();
  assert(prior.store.durable);
  return *prior.store.durable;
}

static void fresh_supervision_is_independent_of_history_and_clock() {
  const auto saved = prior_completion();
  auto corrupt = saved;
  corrupt.checksum ^= 1;
  enum Boot { Empty, Saved, Corrupt, NoClock };
  for (auto boot : {Empty, Saved, Corrupt, NoClock}) {
    const auto prior = boot == Empty ? std::nullopt : std::optional<RefillRecord>(
        boot == Corrupt ? corrupt : saved);
    for (bool full : {false, true}) {
      Monitor m(prior);
      if (boot == NoClock) m.boot_utc.reset();
      const auto restored = m.history.utc();
      m.advance(2050, 0, full ? 97 : 65);
      assert(!m.f.watch.live() && !m.f.watch.result().requested);
      m.advance(6000, 0, full ? 97.2 : 65);
      assert(m.f.watch.live() == full && m.history.utc() == restored && m.store.saves == 0);
      if (full) {
        assert(m.f.watch.result().requested == false && m.history.status() == RecoveryStatus::Live);
      } else {
        // A genuine start can precede the conservative low-level boundary.
        m.advance(5000, 38);
        m.advance(50, 28);
        m.advance(10000, 40, 97);
        assert(m.f.watch.result().requested == true && m.f.watch.result().overdue == false);
        m.advance(5950, 40);
        m.advance(50, 60, 97);
        assert(m.f.watch.result().requested == false);
        m.advance(20000, 0);
      }
      m.complete();
      assert(m.history.utc().has_value() == (boot != NoClock));
      m.advance(20000, 0);
      m.advance(50, 0, 40);
      assert(m.f.watch.result().remaining_s == 120 && m.f.watch.result().overdue == false);
      m.advance(50, NAN);
      assert(m.history.status() == RecoveryStatus::WaitingForInputs);
      m.advance(2050, 0);
      assert(m.history.status() == RecoveryStatus::Live && m.f.watch.result().remaining_s == 120);
    }
  }
}

static void a_pressurized_boot_needs_a_real_fill_before_recording_an_endpoint() {
  enum Path { FlushOnly, ShortBoot, Direct, Rebound, StoppedShort };
  for (auto path : {FlushOnly, ShortBoot, Direct, Rebound, StoppedShort}) {
    Monitor m;
    m.advance(50, 38, 75);
    for (int i = 1; i <= 7; ++i) {
      const double change = path == FlushOnly ? -i : path == ShortBoot ? 0 : i;
      m.advance(3000, 38, 75 + change / 10);
    }
    if (path == FlushOnly || path == ShortBoot) {
      assert(!m.f.watch.live() && !m.f.watch.result().requested);
      m.advance(2050, 0, 97);
      m.advance(6000, 0, 97.2);
      assert(!m.history.utc() && m.store.saves == 0 && m.f.watch.result().requested == false);
    } else {
      const auto &r = m.f.watch.result();
      assert(m.f.result().recovered && r.requested == true && r.overdue == false);
      assert(m.history.status() == RecoveryStatus::Live && std::isnan(r.remaining_s));
      const double level = path == StoppedShort ? 95 : 97;
      m.advance(3000, 38, level);
      m.advance(5950, 38);
      m.advance(50, 60, level);
      const auto time = m.history.utc();
      if (path == Rebound) {
        m.advance(9950, 25, 95);
        m.advance(50, 38);
        m.advance(1000, 53);
        assert(m.f.result().state == OperatingState::Flushing);
      }
      m.advance(50, 15);
      if (path == StoppedShort) {
        assert(!time && m.store.saves == 0 && r.remaining_s == 20);
      } else {
        assert(time == epoch + 30 && time == m.history.utc() && m.store.saves == 1);
        assert(r.requested == false && r.overdue == false && std::isnan(r.remaining_s));
      }
    }
    assert(m.f.diag.attempt() == 0);
    m.complete();
    assert(m.f.diag.attempt() == 1);
  }
}

static void watches_expiry_retries_and_sustained_recovery_do_not_save() {
  Monitor m;
  m.advance(2050, 0, 97);
  m.advance(6000, 0, 97.2);
  assert(m.f.watch.result().requested == false);
  m.advance(50, 0, 40);
  m.advance(120000, 0);
  assert(m.f.watch.result().reason == RefillReason::FailedToStart);
  m.advance(5000, 38);
  m.advance(50, 28);
  m.advance(10000, 40);
  assert(m.f.watch.result().overdue == false);
  m.advance(50, 40, 65);
  m.advance(5950, 40);
  m.advance(50, 60, 65);
  m.advance(50, 15);
  assert(m.f.watch.result().remaining_s == 20);
  m.advance(20000, 7);
  assert(m.f.watch.result().overdue == true);
  m.advance(3200, 38);
  m.advance(50, 15);
  assert(m.f.diag.attempt() == 2 && m.f.watch.result().overdue == true);
  m.advance(15000, 7);
  assert(!m.history.utc() && m.store.saves == 0);
}

static void a_power_cut_can_only_restore_the_last_durable_completion() {
  Monitor m(prior_completion());
  auto reboot = [&](int64_t expected) {
    Monitor next(m.store.durable);
    assert(next.history.status() == RecoveryStatus::Restored && next.history.utc() == expected);
    assert(!next.f.watch.result().requested && !next.f.watch.result().overdue);
  };
  m.complete();
  assert(m.history.utc() == epoch + 14);
  m.advance(19950, 0);
  assert(!m.f.pressure.startup().active() && m.f.pressure.shutdown().active());
  assert(m.store.saves == 0);
  reboot(epoch - 86400 + 14);
  m.advance(50, 0);
  assert(m.store.saves == 1 && m.store.pending);
  reboot(epoch - 86400 + 14);
  m.store.sync();
  reboot(epoch + 14);
  m.advance(60000, 0, 98);
  assert(m.store.saves == 1);
}

static void a_new_startup_can_outlast_the_shutdown_capture() {
  Monitor m;
  m.complete();
  m.advance(9950, 0);
  m.advance(50, 38);
  m.advance(10000, 38);
  assert(m.f.pressure.startup().active() && !m.f.pressure.shutdown().active());
  assert(m.store.saves == 0);
  m.advance(5000, 38);
  assert(m.store.saves == 1 && m.history.utc() == epoch + 14);
}

static void overlapping_captures_save_only_the_newest_completion() {
  Monitor m;
  m.complete();
  m.advance(4000, 0);
  m.complete();  // Second shutdown 18 seconds after the first.
  assert(m.f.diag.attempt() == 2 && m.history.utc() == epoch + 32);
  m.advance(19950, 0);
  assert(m.store.saves == 0);
  m.advance(50, 0);
  m.store.sync();
  assert(m.store.saves == 1 && Monitor(m.store.durable).history.utc() == epoch + 32);
}

static void only_the_original_boot_can_date_an_undated_completion_once() {
  for (bool synced_during_capture : {true, false}) {
    Monitor m(prior_completion());
    m.boot_utc.reset();
    m.complete();
    assert(!m.history.utc());  // The older known time no longer describes the latest event.
    if (synced_during_capture) {
      m.advance(7600, 0);
    } else {
      m.advance(27600, 0);
      assert(m.store.saves == 1);
      m.store.sync();
      Monitor reboot(m.store.durable);
      assert(reboot.history.status() == RecoveryStatus::Restored);
      reboot.advance(2050, 0, 65);
      assert(!reboot.history.utc() && reboot.store.saves == 0);
    }
    m.boot_utc = epoch;
    m.advance(50, 0);  // UTC minus 7 or 27 whole seconds since the observed endpoint.
    assert(m.history.utc() == epoch + 14);
    m.boot_utc = epoch + 3600;
    m.advance(30000, 0);
    m.store.sync();
    assert(m.store.saves == (synced_during_capture ? 1u : 2u));
    assert(Monitor(m.store.durable).history.utc() == epoch + 14);
  }
}

static void corrupt_or_incompatible_history_cannot_supply_a_timestamp() {
  const auto record = prior_completion();
  const RefillCalibration incompatible[] = {
      {1601, 25400, 1000, 30}, {1600, 25401, 1000, 30},
      {1600, 25400, 1001, 30}, {1600, 25400, 1000, 31}};
  for (auto changed : incompatible) {
    RefillStoreFake store;
    store.durable = record;
    RefillHistory history;
    history.restore(store, changed);
    assert(history.status() == RecoveryStatus::InvalidRecord && !history.utc());
  }
  auto damaged = record, obsolete = record, impossible = record;
  damaged.checksum ^= 1;
  --obsolete.version;
  obsolete.checksum = obsolete.crc();
  impossible.utc = 1;
  impossible.checksum = impossible.crc();
  for (auto bad : {damaged, obsolete, impossible, RefillRecord{}}) {
    Monitor m(bad);
    assert(m.history.status() == RecoveryStatus::InvalidRecord && !m.history.utc());
    m.complete();
    m.advance(20000, 0);
    m.store.sync();
    assert(Monitor(m.store.durable).history.utc() == epoch + 14);
  }
}

static void only_a_trusted_clock_can_reject_a_future_date_or_date_a_live_event() {
  Monitor m(prior_completion());
  m.boot_utc = 1;
  m.advance(2050, 0, 65);
  assert(m.history.status() == RecoveryStatus::Restored && m.history.utc());
  m.boot_utc = epoch - 2 * 86400;
  m.advance(50, 0);
  assert(m.history.status() == RecoveryStatus::InvalidRecord && !m.history.utc());
  m.boot_utc = UINT32_MAX;
  m.complete();
  assert(!m.history.utc());
  m.boot_utc = epoch;
  m.advance(20000, 0);
  assert(m.history.utc() == epoch + 16 && m.store.saves == 1);
}

static void store_errors_do_not_block_new_cycles_or_cause_a_write_loop() {
  Monitor m(prior_completion(), true);
  assert(m.history.status() == RecoveryStatus::WaitingForInputs && !m.history.utc());
  m.store.fail_save = true;
  m.complete();
  m.advance(60000, 0);
  assert(m.store.saves == 1 && !m.store.pending && m.history.utc() == epoch + 14);
  m.store.fail_save = false;
  m.complete();
  m.advance(20000, 0);
  m.store.sync();
  assert(m.store.saves == 2 && Monitor(m.store.durable).history.utc() == epoch + 88);
}

int main() {
  fresh_supervision_is_independent_of_history_and_clock();
  a_pressurized_boot_needs_a_real_fill_before_recording_an_endpoint();
  watches_expiry_retries_and_sustained_recovery_do_not_save();
  a_power_cut_can_only_restore_the_last_durable_completion();
  a_new_startup_can_outlast_the_shutdown_capture();
  overlapping_captures_save_only_the_newest_completion();
  only_the_original_boot_can_date_an_undated_completion_once();
  corrupt_or_incompatible_history_cannot_supply_a_timestamp();
  only_a_trusted_clock_can_reject_a_future_date_or_date_a_live_event();
  store_errors_do_not_block_new_cycles_or_cause_a_write_loop();
  std::puts("Refill history scenarios passed");
}
