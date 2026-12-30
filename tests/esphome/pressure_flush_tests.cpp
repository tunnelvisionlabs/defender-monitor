#include "pressure_replay.h"

#include <cmath>
#include <cstdio>

using State = water_monitor::PressureFlush::State;
static constexpr uint32_t stop = 15050;  // From this replay's startup rise.

static void shutdown(Replay &r) {
  r.run(53);
  assert(r.loop.flush().state == State::None);
  r.sample(65);
  assert(r.loop.flush().state == State::Pause);
  r.sample(70);  // The peak must not move the start of the pause.
  assert(r.loop.flush().shutdown_ms == stop);
}

static void confirmation_preserves_the_first_rebound_and_both_clocks() {
  for (int delay : {7000, 10000, 15000}) {
    Replay r;
    r.loop.settings().shutdown_rise = 12;  // The rebound still needs only 10 psi.
    shutdown(r);
    const auto &f = r.loop.flush();
    const float trough = delay == 7000 ? 32 : 25;
    r.through(stop + delay - 50, trough);
    r.through(stop + delay + 4950, trough + 10);
    assert(f.state == State::Pause && f.delay_ms == -1 && std::isnan(f.rebound));
    r.sample(45);
    assert(f.state == State::Repressurizing && f.trough == trough && f.rebound == trough + 10);
    assert(f.delay_ms == delay && f.confirmation_ms == delay + 5000);
    r.through(stop + 30000, 53);  // Same pressure as the original run.
    assert(f.state == State::Repressurizing && r.loop.startup().number() == 1);
    const auto &trace = r.loop.shutdown().trace();
    assert(trace.complete && trace.number == 1);
    const auto &first = trace.points[40 + delay / 50];
    const auto &confirmed = trace.points[40 + (delay + 5000) / 50];
    assert(first.offset_ms == f.delay_ms && first.psi == f.rebound);
    assert(confirmed.offset_ms == f.confirmation_ms && confirmed.psi == 45);
    r.sample(15);
    assert(f.state == State::Finished && f.delay_ms == delay);
  }
}

static void an_edit_during_the_pause_changes_only_the_next_attempt() {
  Replay r;
  shutdown(r);
  const auto &f = r.loop.flush();
  r.through(stop + 9950, 25);
  r.loop.settings().flush_rebound = 40;
  r.sample(38);
  r.sample(53);
  assert(f.state == State::Repressurizing && f.rebound == 38 && f.delay_ms == 10000);
  r.through(stop + 20000, 15);
  r.retry();
  assert(f.state == State::None && f.delay_ms == -1 && f.confirmation_ms == -1);
  shutdown(r);
  r.through(stop + 9950, 25);
  r.sample(38);
  r.sample(53);
  assert(f.state == State::Pause && f.delay_ms == -1);
  r.sample(53);
  assert(f.state == State::Repressurizing && f.rebound == 53 && f.delay_ms == 10050);
}

static void a_low_pause_cannot_turn_a_rebound_into_a_retry() {
  for (bool flush : {false, true}) {
    Replay r;
    r.loop.settings().idle = 10;
    shutdown(r);
    const auto &f = r.loop.flush();
    r.through(stop + 9950, 14);  // Below the independent 15 psi retry threshold.
    assert(f.state == State::Pause);
    if (flush) {
      r.sample(38);
      r.sample(53);
      assert(f.state == State::Repressurizing && f.delay_ms == 10000);
      r.sample(14);
      assert(f.state == State::Repressurizing);
    }
    r.sample(10);
    assert(f.state == (flush ? State::Finished : State::DirectDecay));
    assert(f.delay_ms == (flush ? 10000 : -1) && r.loop.startup().number() == 1);
    r.retry();
    assert(r.loop.startup().number() == 2 && f.state == State::None);
  }
}

static void incomplete_or_late_evidence_does_not_establish_a_flush() {
  enum Scenario { Plateau, MissedDip, SmallRise, SingleHigh, TooLate, Invalid, Gap, LowPair };
  for (auto scenario : {Plateau, MissedDip, SmallRise, SingleHigh, TooLate, Invalid, Gap, LowPair}) {
    Replay r;
    if (scenario == MissedDip) r.loop.settings().flush_dip = 24.5f;
    if (scenario == LowPair) r.loop.settings().flush_confirmation = 53.5f;
    shutdown(r);
    if (scenario == Plateau) {
      r.through(stop + 20000, 53);
    } else if (scenario == SmallRise || scenario == SingleHigh || scenario == TooLate) {
      r.through(stop + (scenario == TooLate ? 14900 : 19900), 32);
      if (scenario == TooLate) r.through(stop + 19950, 42);
      else r.sample(scenario == SmallRise ? 41.5f : 32);
      r.sample(53);  // The 42 psi candidate would need confirmation 50 ms sooner.
      r.sample(53);  // A second high after the 20 s deadline cannot rescue it.
    } else {
      r.through(stop + 9950, 25);
      r.sample(38);
      if (scenario == Invalid) r.sample(NAN);
      if (scenario == Gap) r.next += 101;
      r.through(stop + 20100, 53);
    }
    const auto &f = r.loop.flush();
    assert(f.state == State::Uncertain && f.delay_ms == -1 && f.confirmation_ms == -1);
    assert(std::isnan(f.rebound) && r.loop.startup().number() == 1);
  }
}

static void a_failed_start_never_enters_the_shutdown_pause() {
  Replay r;
  r.engage();
  r.through(6950, 35);
  r.through(15000, 62);
  assert(r.loop.recognition().state == Replay::State::FaultSurge);
  assert(r.loop.flush().state == State::None);
}

int main() {
  confirmation_preserves_the_first_rebound_and_both_clocks();
  an_edit_during_the_pause_changes_only_the_next_attempt();
  a_low_pause_cannot_turn_a_rebound_into_a_retry();
  incomplete_or_late_evidence_does_not_establish_a_flush();
  a_failed_start_never_enters_the_shutdown_pause();
  std::puts("Pressure flush scenarios passed");
}
