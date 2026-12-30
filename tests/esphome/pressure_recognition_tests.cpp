#include "pressure_replay.h"

#include <cmath>
#include <cstdio>

using State = water_monitor::StartupRecognition::State;

static void collapse_before_four_seconds_is_latched_during_capture() {
  Replay r;
  const auto &result = r.loop.recognition();
  r.through(3900, 30);
  r.through(3950, 15);
  assert(result.state == State::EarlyCollapse && result.engagement_ms == -1);
  assert(result.onset_ms == 3950 && result.confirmed_ms == 3950);
  assert(r.loop.startup().active());
  r.through(15000, 40);
  assert(result.state == State::EarlyCollapse && r.loop.startup().summary().complete);

  Replay tuned;
  tuned.loop.settings().minimum = 31;
  tuned.loop.settings().collapse = 14;
  tuned.through(1000, 30);
  tuned.through(1050, 14);
  assert(tuned.loop.recognition().state == State::Starting);
  tuned.through(2000, 31);
  tuned.through(2050, 15);
  assert(tuned.loop.recognition().state == State::Starting);
  tuned.through(2100, 14);
  assert(tuned.loop.recognition().state == State::EarlyCollapse);
}

static void engagement_requires_a_recent_baseline_drop_and_endpoint() {
  enum Scenario { Boundary, Minimum, Drop, Endpoint, TooOld, Missing };
  for (auto scenario : {Boundary, Minimum, Drop, Endpoint, TooOld, Missing}) {
    Replay r;
    auto &settings = r.loop.settings();
    if (scenario == Minimum) settings.minimum = 38.5f;
    if (scenario == Drop) settings.drop = 10.5f;
    if (scenario == Endpoint) settings.engagement_max = 27.5f;
    // Only the first plateau is 10 psi above the endpoint. Its final
    // reading may precede the engagement window by up to 600 ms.
    r.through(scenario == TooOld ? 3350 : 3400, 38);
    r.through(3900, 37);
    r.through(3950, scenario == Missing ? NAN : 37);
    r.through(6050, 28);
    const auto &result = r.loop.recognition();
    assert(result.state == (scenario == Boundary ? State::Engaged : State::Uncertain));
    assert(result.engagement_ms == (scenario == Boundary ? 4000 : -1));
  }
}

static void deep_dip_and_one_high_sample_allow_stable_recovery() {
  Replay r;
  const auto &result = r.loop.recognition();
  r.through(5950, 40);
  r.through(6000, 12);
  assert(result.state == State::Engaged && result.engagement_ms == 6000);
  r.through(6950, 36);
  r.through(7000, 55);
  r.through(8950, 40);
  assert(result.state != State::Running && result.state != State::FaultSurge);
  r.through(9000, 40);
  assert(result.state == State::Running && r.loop.startup().active());
  assert(result.onset_ms == 8000 && result.confirmed_ms == 9000);
  r.through(15000, 40);
  assert(r.loop.startup().summary().complete);
}

static void fault_estimate_precedes_both_confirmation_and_peak() {
  Replay r;
  r.engage();
  const auto &result = r.loop.recognition();
  r.through(6750, 34);
  r.through(6950, 35);
  r.through(7000, 39);  // Exactly 5 psi in 250 ms, only 4 in the last poll.
  r.through(7600, 43);
  r.through(7650, 50);
  assert(result.state == State::Engaged && result.confirmed_ms == -1);
  r.next = 8000;  // 350 ms between highs and 1 s since the qualifying rise.
  r.through(8000, 50);
  assert(result.state == State::FaultSurge && result.onset_ms == 6750);
  assert(result.confirmed_ms == 8000 && r.loop.startup().active());
  r.through(15000, 62);
  assert(result.onset_ms == 6750 && result.confirmed_ms == 8000);
  assert(!r.loop.startup().summary().complete);  // Coverage has a tighter gap limit.
}

static void returning_to_baseline_leaves_a_later_surge_its_own_confirmation_window() {
  for (bool transient : {false, true}) {
    Replay r;
    const auto &result = r.loop.recognition();
    r.through(4950, 38);
    r.through(5000, 28);
    r.through(6350, 35);
    r.through(6400, transient ? 41 : 35);
    r.through(6950, 35);
    r.through(7450, 49);
    r.through(7500, 51);
    assert(result.state == State::Engaged && result.onset_ms == -1 && result.confirmed_ms == -1);
    r.through(7550, 51);
    assert(result.state == State::FaultSurge && result.engagement_ms == 5000);
    assert(result.onset_ms == 6950 && result.confirmed_ms == 7550);
  }
}

static void broken_pairs_and_late_highs_cannot_confirm_a_surge() {
  enum Scenario { Below, Invalid, TooFarApart, PastWindow, PastDeadline };
  for (auto scenario : {Below, Invalid, TooFarApart, PastWindow, PastDeadline}) {
    Replay r;
    r.engage();
    r.through(6550, 35);
    r.through(scenario == PastWindow ? 7950 : 7550, scenario == PastDeadline ? 40 : 35);
    r.through(r.next, 51);
    if (scenario == Below) r.through(7650, 49);
    if (scenario == Invalid) r.through(7650, NAN);
    if (scenario == TooFarApart) r.next = 8000;
    r.through(r.next, 51);
    assert(r.loop.recognition().state != State::FaultSurge);
    if (scenario == PastDeadline) {
      // The rise at 6600 ms never returned to baseline. The high plateau
      // cannot start a second deadline using the 40 psi readings.
      r.through(7700, 51);
      assert(r.loop.recognition().state != State::FaultSurge);
    }
    r.through(15000, 10);
    assert(r.loop.recognition().state == State::Uncertain);
  }
}

static void missing_recovery_samples_require_fresh_evidence() {
  Replay r;
  r.engage();
  r.through(8500, 40);
  r.next = 8700;
  r.through(9650, 40);
  assert(r.loop.recognition().state == State::Uncertain);
  r.through(9700, 40);
  const auto &result = r.loop.recognition();
  assert(result.state == State::Running && result.onset_ms == 8700);
  assert(result.confirmed_ms == 9700);
  r.through(15000, 40);
  assert(!r.loop.startup().summary().complete);
}

static void a_residual_retry_uses_the_new_fault_threshold_and_fresh_offsets() {
  Replay r;
  r.engage();
  r.loop.settings().fault_surge = 52;
  r.through(6950, 35);
  r.through(7050, 51);
  const auto &result = r.loop.recognition();
  assert(result.state == State::FaultSurge && result.confirmed_ms == 7050);
  r.through(14950, 7);
  r.retry();
  assert(r.loop.startup().number() == 2 && result.state == State::Starting);
  assert(result.engagement_ms == -1 && result.onset_ms == -1 && result.confirmed_ms == -1);
  assert(r.loop.startup().previous_trace().complete);
  r.engage();
  r.through(6950, 35);
  r.through(7050, 51);
  assert(result.state == State::Engaged && result.confirmed_ms == -1);
  r.through(15000, 40);
  assert(result.state == State::Running && r.loop.startup().trace().complete);
}

int main() {
  collapse_before_four_seconds_is_latched_during_capture();
  engagement_requires_a_recent_baseline_drop_and_endpoint();
  deep_dip_and_one_high_sample_allow_stable_recovery();
  fault_estimate_precedes_both_confirmation_and_peak();
  returning_to_baseline_leaves_a_later_surge_its_own_confirmation_window();
  broken_pairs_and_late_highs_cannot_confirm_a_surge();
  missing_recovery_samples_require_fresh_evidence();
  a_residual_retry_uses_the_new_fault_threshold_and_fresh_offsets();
  std::puts("Pressure recognition scenarios passed");
}
