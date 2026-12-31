#include "loss_store_fake.h"
#include "monitor_entity_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

static TankVolume calibrated() {
  TankVolume tank;
  TemplateNumberFake empty{1500}, scale{2.794f};
  tank.restore(empty, scale);
  return tank;
}

static void small_changes_accumulate_against_the_displayed_rate() {
  auto tank = calibrated();
  LossStoreFake store;
  LossHistory history;
  history.restore(store, tank);
  Entity<float> rate, age;
  auto check = [&](int minute, double fitted, double hours, double held, unsigned writes) {
    const uint64_t end = minute * 60000;
    const LossCandidate candidate{fitted, end, hours, tank.level().gallons_per_mm};
    history.update(end, 1767225600 + minute * 60, candidate, tank, false, store);
    history.publish(end, rate, age);
    assert(rate.has_state() && age.has_state() && rate.state == float(held) && age.state == 0);
    assert(history.gph() == held && store.saves == writes);
    history.publish(end + 59999, rate, age);
    assert(age.state == 0);
    history.publish(end + 60000, rate, age);
    assert(age.state == 1);
    store.sync();
  };
  check(120, 0.300, 2, 0.300, 1);
  check(125, 0.350, 2, 0.300, 1);
  check(130, 0.355, 2, 0.355, 2);  // Exactly one increment over two hours.
  check(135, 0.305, 2, 0.355, 2);
  check(140, 0.328, 4, 0.355, 2);
  check(145, 0.327, 4, 0.327, 3);
  // The actual fit span can change by milliseconds. Compare implied
  // volume at six decimals, even just to either side of a rounding edge.
  check(150, 0.377, 2.2 - 37 / 3600000., 0.327, 3);
  check(155, 0.377, 2.2 - 35 / 3600000., 0.377, 4);
  check(160, 0, 2, 0, 5);
  check(165, 0.040, 2, 0.040, 6);
}

static void delayed_duplicate_and_out_of_order_inputs_cannot_redate_a_confirmation() {
  const auto tank = calibrated();
  LossStoreFake store;
  LossHistory history;
  history.restore(store, tank);
  constexpr int64_t epoch = 1767225600;
  constexpr uint64_t end = 7200123;
  history.update(end + 61000, epoch + 61, LossCandidate{0.3, end, 2, 0.11}, tank, false, store);
  assert(history.age_minutes(end + 61000) == 1);
  for (auto time : {end, end - 300000, end + 800000}) {
    history.update(end + 120000, epoch + 120, LossCandidate{0, time, 2, 0.11}, tank, false, store);
    assert(history.gph() == 0.3 && history.age_minutes(end + 120000) == 2 && store.saves == 1);
  }
  store.sync();
  history.restore(store, tank);
  history.update(0, epoch + 179, {}, tank, false, store);
  assert(history.age_minutes(0) == 2 && history.age_minutes(1000) == 3);
  history.update(120000, {}, {}, tank, false, store);
  assert(history.age_minutes(120000) == 4 && store.saves == 1);
}

static void reject_invalid_records_and_prefer_the_latest_compatible_revision() {
  auto tank = calibrated();
  LossStoreFake store;
  LossHistory history;
  history.restore(store, tank);
  history.update(0, {}, LossCandidate{0.3, 0, 2, 0.11}, tank, false, store);
  store.sync();
  history.update(600000, {}, LossCandidate{0, 600000, 2, 0.11}, tank, false, store);
  store.sync();
  history.restore(store, tank);
  assert(history.gph() == 0 && std::isnan(history.age_minutes(0)));

  for (int fault = 0; fault < 5; ++fault) {
    auto damaged = store;
    auto &last = *damaged.durable[damaged.latest];
    switch (fault) {
      case 0: ++last.version; break;
      case 1: last.milli_gph = -1; break;
      case 2: ++last.scale_10000; break;
      case 3: last.utc = 1; break;
      case 4: ++last.checksum; break;
    }
    if (fault != 4) last.checksum = last.crc();
    history.restore(damaged, tank);
    assert(history.gph() == 0.3);
  }
  TemplateNumberFake scale{2.794f};
  scale.request(2.8f, [&](float v) {
    assert(tank.edit(scale, TankVolume::Setting::GallonsPerInch, v));
  });
  history.restore(store, tank);
  assert(std::isnan(history.gph()));
}

int main() {
  small_changes_accumulate_against_the_displayed_rate();
  delayed_duplicate_and_out_of_order_inputs_cannot_redate_a_confirmation();
  reject_invalid_records_and_prefer_the_latest_compatible_revision();
  std::puts("Sustained loss confirmation and age scenarios passed");
}
