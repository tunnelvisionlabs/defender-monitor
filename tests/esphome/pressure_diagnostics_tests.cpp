#include "pressure_diagnostics.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <string>

// ESPHome entities cache the last published state independently of native
// API subscribers. A reconnect reads that cache without replaying samples.
template<typename T>
struct Entity {
  T state{};
  bool set = false;
  bool has_state() const { return set; }
  void publish_state(const T &value) {
    state = value;
    set = true;
  }
};

// Feed every conversion to the diagnostics, even while no API client reads
// them. The sampler's 32-bit millis clock can wrap during the longer uptime.
struct Node {
  water_monitor::PressureLoop loop;
  water_monitor::PressureDiagnostics diagnostics;
  Entity<std::string> boot_id, phase, result, summary_result, shutdown;
  Entity<float> number, since, engagement, onset, confirmed, stop, delay, confirmation, rebound;
  uint64_t now = 0;

  explicit Node(uint32_t boot = 0xA012BCDE) { diagnostics.begin(boot, now); }

  bool sample(float psi, uint32_t elapsed = 50) {
    now += elapsed;
    const auto reading = loop.update(0.48f + 0.0192f * psi, static_cast<uint32_t>(now));
    if (!diagnostics.update(loop, reading, now)) return false;
    diagnostics.publish(&boot_id, &phase, &result, &summary_result, &shutdown, &number, &since,
                        &engagement, &onset, &confirmed, &stop, &delay, &confirmation, &rebound);
    return true;
  }

  void hold(float psi, uint32_t duration) {
    for (uint32_t t = 0; t < duration; t += 50) sample(psi);
  }

  ArduinoJson::JsonDocument read() const {
    ArduinoJson::JsonDocument response;
    diagnostics.write(response.to<ArduinoJson::JsonObject>(), now);
    return response;
  }

  void engage() {
    hold(0, 2050);
    assert(read()["phase"] == "Idle");
    assert(sample(38));
    assert(read()["phase"] == "Starting");
    hold(38, 3950);
    assert(sample(28));
    const auto d = read();
    assert(d["phase"] == "Engaged" && d["engagement_ms"] == 4000);
    assert(phase.state == "Engaged" && engagement.state == 4);
    assert(d["startup_result"] == "In progress" && d["confirmed_ms"].isNull());
  }

  void run() {
    engage();
    hold(40, 4950);
    assert(sample(40));
    const auto d = read();
    assert(d["phase"] == "Running" && d["startup_result"] == "Running");
    assert(d["onset_ms"] == 8000 && d["confirmed_ms"] == 9000);
    assert(result.state == "Running" && onset.state == 8 && confirmed.state == 9);
    assert(number.has_state() && std::isnan(number.state));
    assert(d["phase_since_ms"] == now && d["phase_age_ms"] == 0);
    assert(d["attempt"] == 1 && d["summary_attempt"] == 0 && d["capture"] == "Recording");
    hold(40, 5950);
    assert(sample(40));
    const auto summary = read();
    assert(summary["summary_attempt"] == 1 && summary["summary_result"] == "Running");
    assert(summary["phase_age_ms"] == 6000 && summary["capture"] == "Complete");
  }
};

static void a_retry_clears_current_offsets_and_preserves_the_completed_attempt() {
  Node n;
  n.engage();
  n.hold(35, 2950);
  n.sample(51);
  assert(n.sample(51));
  auto d = n.read();
  assert(d["phase"] == "Failed startup" && d["startup_result"] == "Fault surge");
  assert(d["shutdown_ms"] == 6950 && d["onset_ms"] == 6950 && d["confirmed_ms"] == 7050);
  assert(n.stop.state == 6.95f && n.confirmed.state == 7.05f && n.since.state == n.now / 1000.0f);
  assert(d["phase_since_ms"] == n.now && d["summary_result"] == "Waiting");
  n.hold(7, 9950);  // Finish the capture and arm a residual-pressure retry.
  assert(n.sample(30));
  d = n.read();
  assert(d["boot_id"] == "A012BCDE" && d["attempt"] == 2 && d["summary_attempt"] == 1);
  assert(d["startup_result"] == "In progress" && d["summary_result"] == "Fault surge");
  assert(n.boot_id.state == "A012BCDE" && n.result.state == "In progress");
  assert(n.number.state == 1 && n.summary_result.state == "Fault surge");
  assert(std::isnan(n.engagement.state) && std::isnan(n.stop.state) && std::isnan(n.confirmed.state));
  assert(d["capture"] == "Recording" && d["confirmed_ms"].isNull());
  assert(d["engagement_ms"].isNull() && d["shutdown_ms"].isNull() && d["onset_ms"].isNull());
  assert(n.sample(15));
  d = n.read();
  assert(d["phase"] == "Failed startup" && d["startup_result"] == "Early collapse");
  assert(n.phase.state == "Failed startup" && n.result.state == "Early collapse");
  assert(d["onset_ms"] == 50 && d["confirmed_ms"] == 50 && d["summary_attempt"] == 1);
  n.hold(7, 14950);
  d = n.read();
  assert(d["summary_attempt"] == 2 && d["summary_result"] == "Early collapse");
}

static void reconnect_recovers_the_rebound_without_restarting_the_phase_clock() {
  Node n;
  n.now = UINT32_MAX - 6000;
  n.run();
  assert(n.sample(60));
  auto d = n.read();
  assert(d["phase"] == "Shutdown pause" && d["shutdown_result"] == "Pending");
  assert(d["shutdown_ms"] == 15050 && d["rebound_delay_ms"].isNull());
  // Disconnect before the rebound. Delay dates the first supported rise,
  // but phase age starts at confirmation one second later.
  n.hold(25, 9950);
  n.hold(38, 1000);
  assert(n.sample(53));
  const uint64_t confirmation = n.now;
  n.hold(53, 15000);
  d = n.read();
  assert(d["phase"] == "Repressurizing" && d["shutdown_result"] == "Rebound");
  assert(n.phase.state == "Repressurizing" && n.shutdown.state == "Rebound");
  assert(n.delay.state == 10 && n.confirmation.state == 11 && n.rebound.state == 38);
  assert(d["rebound_delay_ms"] == 10000 && d["rebound_confirmation_ms"] == 11000);
  assert(d["rebound_psi"] == 38 && d["attempt"] == 1 && d["startup_result"] == "Running");
  assert(d["uptime_ms"] == n.now && d["phase_since_ms"] == confirmation);
  assert(d["phase_age_ms"] == 15000);
  assert(!n.sample(53));
  assert(n.read()["phase_age_ms"] == 15050);
  assert(n.sample(15));
  d = n.read();
  assert(d["phase"] == "Idle" && d["shutdown_result"] == "Finished");
  assert(d["rebound_delay_ms"] == 10000);
  n.hold(7, 2000);
  assert(n.sample(30));
  assert(n.phase.state == "Starting" && n.shutdown.state == "None");
  assert(std::isnan(n.delay.state) && std::isnan(n.confirmation.state) && std::isnan(n.rebound.state));

  Node rebooted(0xBEE);
  d = rebooted.read();
  assert(d["boot_id"] == "00000BEE" && d["attempt"] == 0 && d["summary_attempt"] == 0);
  assert(d["capture"] == "Waiting" && d["shutdown_ms"].isNull());
  assert(d["phase"] == "Unknown" && d["startup_result"] == "Waiting");
  assert(d["shutdown_result"] == "None" && d["rebound_delay_ms"].isNull());
  assert(rebooted.sample(NAN));
  assert(rebooted.phase.state == "Unknown" && rebooted.boot_id.state == "00000BEE");
}

static void a_gap_cannot_imply_either_direct_decay_or_a_zero_delay_flush() {
  for (bool gap : {false, true}) {
    Node n;
    n.run();
    n.sample(60);
    n.hold(25, 1000);
    assert(n.sample(15, gap ? 151 : 50));
    const auto d = n.read();
    assert(d["phase"] == (gap ? "Unknown" : "Idle"));
    assert(d["shutdown_result"] == (gap ? "Uncertain" : "Direct decay"));
    assert(n.shutdown.state == (gap ? "Uncertain" : "Direct decay") && std::isnan(n.delay.state));
    assert(d["rebound_delay_ms"].isNull() && d["rebound_confirmation_ms"].isNull());
    assert(d["rebound_psi"].isNull());
  }
}

static void lost_continuity_cannot_revive_an_old_run_or_idle_phase() {
  Node n;
  n.run();
  n.hold(7, 2050);
  assert(n.phase.state == "Idle");
  n.sample(NAN);
  n.sample(7);
  n.hold(16, 3000);
  assert(n.phase.state == "Unknown" && n.result.state == "Running");
  n.hold(7, 2050);
  assert(n.phase.state == "Idle");
  n.sample(30);
  assert(n.phase.state == "Starting" && n.read()["attempt"] == 2);

  Node after_decay;
  after_decay.run();
  after_decay.sample(60);
  after_decay.sample(15);
  assert(after_decay.phase.state == "Idle");
  after_decay.sample(45, 500);
  after_decay.hold(45, 1000);
  assert(after_decay.phase.state == "Unknown" && after_decay.shutdown.state == "Direct decay");
}

static void missed_engagement_leaves_an_uncertain_startup_summary() {
  Node n;
  n.hold(0, 2050);
  n.hold(38, 4000);
  n.sample(20, 2200);
  n.hold(20, 8850);
  const auto d = n.read();
  assert(d["phase"] == "Unknown" && d["startup_result"] == "Uncertain");
  assert(d["capture"] == "Incomplete");
  assert(d["summary_attempt"] == 1 && d["summary_result"] == "Uncertain");
  assert(d["engagement_ms"].isNull() && d["confirmed_ms"].isNull());
}

int main() {
  a_retry_clears_current_offsets_and_preserves_the_completed_attempt();
  reconnect_recovers_the_rebound_without_restarting_the_phase_clock();
  a_gap_cannot_imply_either_direct_decay_or_a_zero_delay_flush();
  lost_continuity_cannot_revive_an_old_run_or_idle_phase();
  missed_engagement_leaves_an_uncertain_startup_summary();
  std::puts("Pressure diagnostics scenarios passed");
}
