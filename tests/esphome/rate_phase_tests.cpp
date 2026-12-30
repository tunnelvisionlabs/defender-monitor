#include "pressure_diagnostics.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using water_monitor::RatePhase;

struct Sampler {
  water_monitor::PressureLoop loop;
  water_monitor::PressureDiagnostics diagnostics;
  uint64_t now = UINT32_MAX - 5000;

  Sampler() {
    diagnostics.begin(1, now);
    assert(diagnostics.attempt() == 0 && diagnostics.rate_phase() == RatePhase::Unknown);
    assert(diagnostics.last_sample_ms() == 0);
    hold(0, 2050);
    assert(diagnostics.rate_phase() == RatePhase::Off);
  }

  RatePhase sample(float psi, uint32_t elapsed_ms = 50) {
    now += elapsed_ms;
    const auto reading = loop.update(0.48f + 0.0192f * psi, static_cast<uint32_t>(now));
    diagnostics.update(loop, reading, now);
    return diagnostics.rate_phase();
  }

  void hold(float psi, uint32_t duration_ms) {
    for (uint32_t t = 0; t < duration_ms; t += 50) sample(psi);
  }

  void engage() {
    assert(sample(38) == RatePhase::Starting && diagnostics.attempt() == 1);
    hold(38, 3950);
    assert(sample(28) == RatePhase::Engaged);
  }

  void check_public_phase(const char *phase) const {
    ArduinoJson::JsonDocument response;
    diagnostics.write(response.to<ArduinoJson::JsonObject>(), now);
    assert(response["phase"] == phase);
  }
};

static void early_collapse_starts_off_at_the_low_event_before_idle_or_retry() {
  Sampler s;
  s.loop.settings().idle = 10;
  assert(s.sample(38) == RatePhase::Starting);
  assert(s.sample(15) == RatePhase::Off);
  s.check_public_phase("Failed startup");
  s.hold(7, 16950);
  s.check_public_phase("Idle");
  assert(s.diagnostics.rate_phase() == RatePhase::Off);
  assert(s.sample(20) == RatePhase::Starting && s.diagnostics.attempt() == 2);
}

static void a_fault_needs_a_later_low_at_the_frozen_limit_even_without_public_updates() {
  Sampler s;
  s.loop.settings().idle = 10;
  s.engage();
  s.loop.settings().idle = 15;
  s.hold(35, 2950);
  assert(s.sample(51) == RatePhase::Engaged);
  assert(s.sample(51) == RatePhase::Failed);
  assert(s.sample(14) == RatePhase::Failed);
  assert(s.sample(10) == RatePhase::Off);
  assert(s.diagnostics.last_sample_ms() == s.now);
  assert(s.sample(14) == RatePhase::Off);
  s.check_public_phase("Failed startup");
  s.hold(7, 10000);
  s.check_public_phase("Idle");
  assert(s.diagnostics.rate_phase() == RatePhase::Off);
}

static void pause_and_rebound_belong_to_the_same_shutdown() {
  Sampler s;
  s.engage();
  s.hold(40, 4950);
  assert(s.sample(40) == RatePhase::Running);
  assert(s.sample(60) == RatePhase::Shutdown);
  s.check_public_phase("Shutdown pause");
  s.hold(25, 9950);
  assert(s.sample(38) == RatePhase::Shutdown);
  assert(s.sample(53) == RatePhase::Shutdown);
  s.check_public_phase("Repressurizing");
  assert(s.sample(15) == RatePhase::Off && s.diagnostics.attempt() == 1);
}

static void stale_or_invalid_pressure_needs_fresh_phase_evidence() {
  Sampler s;
  s.engage();
  s.hold(40, 11000);
  assert(s.diagnostics.rate_phase(s.now + 150) == RatePhase::Running);
  assert(s.diagnostics.rate_phase(s.now + 151) == RatePhase::Unknown);
  assert(s.sample(40, 151) == RatePhase::Unknown);
  s.hold(7, 2050);
  assert(s.diagnostics.rate_phase() == RatePhase::Off);
  assert(s.sample(NAN) == RatePhase::Unknown);
  assert(s.diagnostics.last_sample_ms() == s.now);
  assert(s.sample(7) == RatePhase::Unknown);
  s.hold(7, 2000);
  assert(s.diagnostics.rate_phase() == RatePhase::Off && s.diagnostics.attempt() == 1);
}

int main() {
  early_collapse_starts_off_at_the_low_event_before_idle_or_retry();
  a_fault_needs_a_later_low_at_the_frozen_limit_even_without_public_updates();
  pause_and_rebound_belong_to_the_same_shutdown();
  stale_or_invalid_pressure_needs_fresh_phase_evidence();
  std::puts("Pressure rate phases passed");
}
