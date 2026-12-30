#include "tank_volume.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using water_monitor::TankVolume;
using Setting = TankVolume::Setting;

struct Sensor {
  float state = NAN;
  void publish_state(float value) { state = value; }
};

struct Monitor {
  TemplateNumberFake empty{0}, scale{0};
  TankVolume tank;
  Sensor available, relative;

  void boot() {
    empty.setup();
    scale.setup();
    tank.restore(empty, scale);
    tank.publish(available, relative);
  }

  void edit(Setting setting, float requested) {
    auto &number = setting == Setting::EmptyMm ? empty : scale;
    number.request(requested, [&](float x) {
      if (tank.edit(number, setting, x)) tank.publish(available, relative);
    });
  }

  void observe(float metres, uint64_t at) {
    tank.observe(metres, at, false);
    tank.publish(available, relative);
  }

  void unknown() const {
    assert(std::isnan(available.state) && std::isnan(relative.state));
  }

  void expect(float usable, float signed_volume) const {
    assert(std::fabs(available.state - usable) < 0.001);
    assert(std::fabs(relative.state - signed_volume) < 0.001);
  }
};

static void usable_water_floors_only_valid_negative_volumes() {
  Monitor m;
  m.boot();
  m.unknown();
  m.observe(0.9746f, 0);
  m.unknown();
  m.edit(Setting::EmptyMm, 1000);
  m.unknown();
  m.edit(Setting::GallonsPerInch, 2);
  m.expect(2, 2);
  assert(std::fabs(m.tank.level().gallons_per_mm - 0.07874015748) < 1e-9);
  m.observe(1.0f, 1000);
  m.expect(0, 0);
  m.observe(1.0254f, 2000);
  m.expect(0, -2);
  m.edit(Setting::EmptyMm, 0);
  m.unknown();
  m.edit(Setting::EmptyMm, 1000);
  m.expect(0, -2);
  m.edit(Setting::GallonsPerInch, 0);
  m.unknown();
}

static void published_half_mm_means_retain_their_volume_and_distinct_neighbours() {
  Monitor m;
  m.empty.saved = 1385;
  m.scale.saved = 2.7888f;
  m.boot();
  uint64_t now = 0;
  for (float mm : {513.5f, 514.5f}) {
    const float metres = mm / 1000.f;
    const double expected = (1385 - mm) * 2.7888 / 25.4;
    const auto &level = m.tank.level();
    m.observe(metres, ++now);
    assert(std::abs(level.available_gallons - expected) < 1e-10);
    m.observe(std::nextafter(metres, 0.f), ++now);
    assert(level.available_gallons > expected && level.moved_at_ms == now);
    m.observe(std::nextafter(metres, 1.f), ++now);
    assert(level.available_gallons < expected && level.moved_at_ms == now);
  }
}

static void recalibration_changes_the_baseline_without_moving_or_refreshing_it() {
  Monitor m;
  m.empty.saved = 1000;
  m.scale.saved = 2;
  m.boot();
  const auto &s = m.tank.level();
  m.observe(0.980f, 0);
  m.observe(0.9873f, 1000);
  m.expect(1, 1);
  const auto series = s.series, revision = s.revision;
  assert(s.moved_at_ms == 1000);
  m.edit(Setting::GallonsPerInch, 2);
  assert(s.moved_at_ms == 1000 && s.series == series && s.revision == revision);
  m.edit(Setting::GallonsPerInch, 4);
  m.expect(2, 2);
  assert(!s.moved_at_ms && s.observed_at_ms == 1000);
  assert(s.series != series && s.revision == revision + 1);
  m.observe(0.9873f, 61000);
  assert(s.observed_at_ms == 61000 && !s.moved_at_ms);
  m.edit(Setting::EmptyMm, 1254);
  m.expect(42, 42);
  assert(s.revision == revision + 2 && s.observed_at_ms == 61000 && !s.moved_at_ms);
  m.boot();
  m.unknown();
  assert(!s.observed_at_ms && !s.moved_at_ms);
  assert(m.empty.state == 1254 && m.scale.state == 4);
  m.observe(0.9873f, 0);
  m.expect(42, 42);
  assert(!s.moved_at_ms);
}

static void failed_edits_preserve_saved_geometry_and_invalid_preferences_restore_independently() {
  Monitor m;
  m.boot();
  m.edit(Setting::EmptyMm, 150);
  m.edit(Setting::GallonsPerInch, 0.0003f);
  m.observe(0.150f, 0);
  m.expect(0, 0);
  const auto revision = m.tank.level().revision;
  for (float x : {-1.f, 1.f, 149.f, 150.5f, 40001.f, NAN, INFINITY})
    m.edit(Setting::EmptyMm, x);
  for (float x : {-0.0001f, 0.00001f, 1.23455f, 99.99995f, 100.0001f, NAN, INFINITY})
    m.edit(Setting::GallonsPerInch, x);
  assert(m.tank.level().revision == revision);
  m.expect(0, 0);
  assert(m.empty.state == 150 && m.scale.state == 0.0003f);
  m.boot();
  assert(m.empty.state == 150 && m.scale.state == 0.0003f);
  m.edit(Setting::EmptyMm, 149);
  m.edit(Setting::EmptyMm, 40000);
  m.edit(Setting::GallonsPerInch, 1.00005f);
  m.edit(Setting::GallonsPerInch, 99.9999f);
  m.boot();
  assert(m.empty.state == 40000 && m.scale.state == 99.9999f);
  m.edit(Setting::GallonsPerInch, 100);
  m.observe(40, 0);
  m.expect(0, 0);
  m.empty.saved = 149;
  m.boot();
  assert(m.empty.state == 0 && m.scale.state == 100);
  m.observe(1, 1000);
  m.unknown();
  m.empty.saved = 1000;
  m.scale.saved = NAN;
  m.boot();
  assert(m.empty.state == 1000 && m.scale.state == 0);
  m.observe(1, 2000);
  m.unknown();
}

static void unsupported_distances_stay_unknown_across_edits_until_recovery() {
  Monitor m;
  m.empty.saved = 1000;
  m.scale.saved = 2;
  m.boot();
  uint64_t now = UINT32_MAX;
  for (float bad : {0.f, 0.14999f, 40.001f, NAN, INFINITY, -INFINITY}) {
    m.observe(0.9873f, now++);
    m.expect(1, 1);
    assert(!m.tank.level().moved_at_ms);
    m.observe(bad, now++);
    m.unknown();
    m.edit(Setting::GallonsPerInch, 4);
    m.unknown();
    m.edit(Setting::GallonsPerInch, 2);
  }
}

int main() {
  usable_water_floors_only_valid_negative_volumes();
  published_half_mm_means_retain_their_volume_and_distinct_neighbours();
  recalibration_changes_the_baseline_without_moving_or_refreshing_it();
  failed_edits_preserve_saved_geometry_and_invalid_preferences_restore_independently();
  unsupported_distances_stay_unknown_across_edits_until_recovery();
  std::puts("Tank calibration scenarios passed");
}
