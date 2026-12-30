#include "loss_monitor.h"
#include "monitor_entity_fake.h"
#include "refill_cycle_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using namespace water_monitor;

struct Measurement : CycleFake {
  LossMonitor monitor;
  Entity<bool> active;
  Entity<float> minutes;
  std::optional<LossCandidate> candidate;

  Measurement() : CycleFake(80, 3) { level.gallons_per_mm = 2.794 / 25.4; }

  void tick(float psi, std::optional<double> gallons = {}) {
    sample(psi, 50, gallons);
    candidate = monitor.update(now, level, diag, cycle, watch);
    monitor.publish(active, minutes);
  }

  void seconds(unsigned count, float psi = 0) {
    for (unsigned i = 0; i < count * 20; ++i) tick(psi);
  }

  void clear_idle() {
    seconds(3);
    tick(0, 80);
    seconds(6);
    tick(0, 80);
    assert(watch.progress() == RefillProgress::Clear);
    expect(0);
  }

  void expect(float elapsed) const {
    if (minutes.state != elapsed)
      std::fprintf(stderr, "At %llu ms expected %.6f min, received %.6f min\n",
                   static_cast<unsigned long long>(now), elapsed, minutes.state);
    assert(active.has_state() && active.state == (elapsed > 0));
    assert(minutes.has_state() && minutes.state == elapsed);
  }
};

static void an_unchanged_supported_level_can_qualify_without_a_subscriber() {
  Measurement m;
  m.clear_idle();
  Entity<bool> restored;
  Entity<float> window;
  for (int minute = 1; minute <= 120; ++minute) {
    for (int i = 1; i < 1200; ++i) m.tick(0);
    m.tick(0, 80);
    m.expect((minute / 5) * 5);
    if (minute < 120) assert(!m.candidate);
  }
  assert(m.candidate && m.candidate->gph == 0 && m.candidate->end_ms == m.now);
  m.monitor.publish(restored, window);
  assert(restored.state && window.state == 120);
  m.tick(0);
  assert(!m.candidate);
  m.tick(0, 79.5);  // A draw before the next one-second check.
  m.expect(0);
  m.seconds(300);
  m.expect(5);
}

static void an_outage_or_changed_calibration_requires_a_new_window() {
  for (int interruption = 0; interruption < 5; ++interruption) {
    Measurement m;
    m.clear_idle();
    m.seconds(300);
    m.expect(5);
    switch (interruption) {
      case 0: m.tick(NAN); break;
      case 1: m.tick(0, NAN); break;
      case 2: ++m.level.series; m.tick(0, 80); break;  // Gap between reports.
      case 3: ++m.level.revision; m.tick(0); break;    // Same scale, different empty distance.
      case 4: m.now -= 2000; m.tick(0, 80); break;
    }
    m.expect(0);
    m.tick(0, 80);
    m.seconds(298);
    m.expect(0);
    m.seconds(6);
    m.expect(5);
  }
}

static void an_idle_label_alone_cannot_prove_a_quiet_period() {
  Measurement m;
  m.seconds(3);
  m.tick(0, 65);
  m.seconds(305);
  assert(m.result().state == OperatingState::Idle && !m.watch.live());
  m.expect(0);
  m.tick(0, 40);
  m.seconds(305);
  assert(m.watch.result().overdue == true);
  m.expect(0);
  m.tick(0, 80);
  m.seconds(305);
  m.expect(0);  // Water alone cannot clear the alarm.
}

static void startup_and_flush_break_a_previously_clear_interval() {
  Measurement m;
  m.clear_idle();
  m.seconds(300);
  m.expect(5);
  m.tick(38);
  m.expect(0);
  m.seconds(4, 38);
  m.tick(28, 80);
  m.seconds(11, 40);
  m.tick(60, 80);
  assert(m.result().outcome == RefillOutcome::Completed);
  m.seconds(10, 25);
  m.tick(38);
  m.tick(53);
  m.seconds(305, 53);
  assert(m.result().state == OperatingState::Flushing);
  m.expect(0);
  m.tick(15);
  m.seconds(300, 15);
  m.expect(5);
  // A pressure rise below the retry threshold can preserve the Idle
  // label. The independent quiet limit is fixed at 15 psi.
  m.tick(16);
  assert(m.result().state == OperatingState::Idle);
  m.expect(0);
}

int main() {
  an_unchanged_supported_level_can_qualify_without_a_subscriber();
  an_outage_or_changed_calibration_requires_a_new_window();
  an_idle_label_alone_cannot_prove_a_quiet_period();
  startup_and_flush_break_a_previously_clear_interval();
  std::puts("Sustained loss eligibility and reporting passed");
}
