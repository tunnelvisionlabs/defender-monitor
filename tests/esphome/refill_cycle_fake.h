#pragma once

#include "refill_watch.h"
#include "template_number_fake.h"

#include <cmath>
#include <optional>

// Drive the production sampler and detector. Supply unrounded US gallons at
// the supported radar output boundary, including repeated observations.
struct CycleFake {
  uint64_t now = 0;
  water_monitor::PressureDiagnostics diag;
  water_monitor::PressureLoop pressure;
  water_monitor::TankLevel level;
  water_monitor::RefillCycle cycle;
  water_monitor::RefillWatch watch;

  explicit CycleFake(float full = 100, float tolerance = 3) {
    diag.begin(1, now);
    TemplateNumberFake f{full}, t{tolerance}, start{40};
    cycle.full.restore(f);
    cycle.tolerance.restore(t);
    watch.start.restore(start);
    level.gallons_per_mm = 0.1;
  }

  decltype(auto) result() const { return cycle.result(); }
  void update() {
    cycle.update(now, diag, pressure, level);
    watch.update(now, diag, cycle, level);
  }

  // Two callbacks can run before one monitor pass. Keep the report's
  // timestamp relative to the conversion, even if it arrived first.
  void observe(double gallons, int offset_ms = 0) {
    const auto at = now + offset_ms;
    if (at > now) now = at;
    if (!std::isfinite(gallons)) {
      level.observed_at_ms.reset();
      level.moved_at_ms.reset();
    } else {
      if (!level.observed_at_ms) ++level.series;
      else if (gallons != level.available_gallons) level.moved_at_ms = at;
      level.observed_at_ms = at;
    }
    level.relative_gallons = level.available_gallons = gallons;
    update();
  }

  // An omitted level leaves the previous reading cached. NaN signals loss.
  void sample(float psi, uint32_t elapsed_ms = 50, std::optional<double> gallons = std::nullopt,
              int level_offset_ms = 0) {
    now += elapsed_ms;
    const auto reading = pressure.update(0.48f + 0.0192f * psi, static_cast<uint32_t>(now));
    diag.update(pressure, reading, now);
    if (gallons) observe(*gallons, level_offset_ms);
    else update();
  }

  void hold(float psi, uint32_t duration_ms) {
    while (duration_ms >= 50) {
      sample(psi);
      duration_ms -= 50;
    }
    if (duration_ms) sample(psi, duration_ms);
  }

  // Consecutive calls place engagement at +5 s and end capture at +15 s.
  void idle() { hold(0, 2050); }
  void start() { sample(38); }
  void engage() {
    hold(38, 4950);
    sample(28);
  }
  void run() { hold(40, 10000); }
};
