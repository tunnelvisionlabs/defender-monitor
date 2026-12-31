#include "radar_reporting.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using water_monitor::RadarReportGate;

// Score only after both gates have acquired the stream. For sustained
// outages count the first loss and the return to stable input as genuine.
struct Metrics {
  bool available = true;
  int unavailable_ms = 0, false_edges = 0, loss_ms = -1, recovery_ms = -1;

  void check(bool valid, int now, int loss, int recovery) {
    if (!available) unavailable_ms += 1000;
    if (available == valid) return;
    available = valid;
    if (loss >= 0 && !valid && now >= loss && loss_ms < 0) loss_ms = now - loss;
    else if (loss >= 0 && valid && now >= recovery && recovery_ms < 0) recovery_ms = now - recovery;
    else ++false_edges;
  }

  void print() const {
    std::printf(" %d/%d/%d/%d", unavailable_ms, false_edges, loss_ms, recovery_ms);
  }
};

static void compare_ten_hz_streams(float psi) {
  struct Case {
    const char *name;
    int first_bad, recovery;
    bool lone_good = false, silence = false;
  };
  const Case cases[] = {{"before", 5900, 6000}, {"at", 6000, 6100}, {"after", 6100, 6200},
                        {"cluster", 6000, 7100}, {"invalid", 6000, 14000},
                        {"lone good", 6000, 14000, true}, {"silence", 6100, 14000, false, true}};
  for (const auto &c : cases) {
    RadarReportGate gate;
    Metrics old, current;
    const bool isolated = c.recovery - c.first_bad == 100;
    // Measure silence from the last frame. Otherwise use the first bad one.
    const int loss = isolated ? -1 : c.silence ? 6000 : c.first_bad;
    int last_frame = 0;
    bool latest_valid = false, available = false;
    for (int t = 0; t <= 20000; t += 100) {
      const bool outage = t >= c.first_bad && t < c.recovery;
      if (!(outage && c.silence)) {
        latest_valid = !outage || (c.lone_good && t == 10000);
        gate.sample(latest_valid ? 0.8f : NAN, t, !t || t - last_frame >= 3000);
        last_frame = t;
      }
      if (t % 1000) continue;
      const auto result = gate.report(psi, t);
      if (isolated && psi == 30 && t == 7000) assert(result && *result == 0.8f);
      if (result) {
        if (t && !std::isfinite(*result)) assert(available);  // Report a loss once.
        available = std::isfinite(*result);
      }
      if (t < 3000) continue;
      // Previous availability used the latest field at each check until stale.
      old.check(latest_valid && t - last_frame < 3000, t, loss, c.recovery);
      current.check(available, t, loss, c.recovery);
    }
    std::printf("%.0f psi %-9s", psi, c.name);
    old.print();
    current.print();
    std::puts("");
    assert(current.false_edges == 0 && current.available);
    if (isolated) {
      assert(!current.unavailable_ms && old.false_edges == (c.first_bad == 6000 ? 2 : 0));
    } else {
      assert(old.false_edges == (c.lone_good ? 2 : 0));
      assert(current.loss_ms == (c.silence ? 3000 : 1000));
      assert(current.recovery_ms == (c.silence ? 1000 : c.recovery == 7100 ? 900 : 2000));
    }
  }
}

static void coverage_and_age_boundaries_use_actual_frame_times() {
  for (uint32_t age : {1000, 1001}) {
    RadarReportGate gate;
    gate.sample(0.8f, 0, true);
    gate.sample(0.9f, 500, false);
    gate.sample(NAN, 500 + age, false);
    const auto report = gate.report(2, 500 + age);
    assert(report && (age == 1000 ? *report == 0.9f : std::isnan(*report)));
  }
  for (uint32_t now : {2999, 3000}) {
    RadarReportGate gate;
    gate.sample(NAN, 0, true);
    gate.sample(0.8f, 1000, false);
    gate.sample(NAN, 2000, false);
    gate.sample(0.9f, now, false);
    // At exactly 3 s the oldest invalid frame expires, leaving 2 of 3 valid.
    assert(std::isfinite(gate.report(30, now).value()) == (now == 3000));
  }
  for (bool oldest_valid : {false, true}) {
    RadarReportGate gate;
    for (int i = 0; i < 65; ++i) {
      const bool valid = i ? i >= (oldest_valid ? 23 : 22) : oldest_valid;
      gate.sample(valid ? 0.8f : NAN, i * 10, i == 0);
    }
    // Both streams have 43 valid frames. The latest 64 retain 42 or 43.
    assert(std::isfinite(gate.report(2, 640).value()) == !oldest_valid);
  }
}

static void slow_input_needs_distinct_arrivals_and_fresh_recovery() {
  RadarReportGate gate;
  gate.sample(0.9f, 0, true);
  gate.sample(0.8f, 0, false);
  assert(std::isnan(gate.report(2, 0).value()));
  gate.sample(0.7f, 1000, false);
  assert(gate.report(2, 1000).value() == 0.7f);
  gate.sample(NAN, 2000, false);
  assert(!gate.report(2, 2000));
  gate.sample(NAN, 3000, false);
  assert(std::isnan(gate.report(2, 3000).value()));
  gate.sample(0.8f, 4000, false);
  assert(!gate.report(30, 4000));
  gate.sample(0.9f, 5000, false);
  assert(gate.report(30, 5000).value() == 0.9f);
  assert(!gate.report(NAN, 6000));
  assert(!gate.report(2, 7999));
  assert(std::isnan(gate.report(2, 8000).value()));
  assert(!gate.report(2, 9000));
}

static void a_lone_good_frame_cannot_reuse_pre_loss_evidence() {
  RadarReportGate gate;
  for (uint32_t t : {0, 50, 100}) gate.sample(0.8f, t, t == 0);
  assert(gate.report(2, 100).value() == 0.8f);
  gate.sample(NAN, 1050, false);
  gate.sample(NAN, 1100, false);
  assert(std::isnan(gate.report(2, 1100).value()));
  // Counting the old frames would now give four valid out of six.
  gate.sample(0.9f, 2100, false);
  assert(!gate.report(2, 2100));
  gate.sample(0.7f, 3100, false);
  assert(gate.report(2, 3100).value() == 0.7f);
}

int main() {
  std::puts("Previous then current: unavailable ms / false transitions / loss ms / recovery ms");
  compare_ten_hz_streams(2);
  compare_ten_hz_streams(30);
  coverage_and_age_boundaries_use_actual_frame_times();
  slow_input_needs_distinct_arrivals_and_fresh_recovery();
  a_lone_good_frame_cannot_reuse_pre_loss_evidence();
}
