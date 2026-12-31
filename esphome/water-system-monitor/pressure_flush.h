#pragma once

#include <cmath>
#include <cstdint>

#include "pressure_settings.h"

namespace water_monitor {

// Pressure evidence for the current attempt only. Shutdown is measured
// from startup. Both rebound offsets are from shutdown, with -1 for absent.
// Keep the confirmed timing after the pressure returns to idle.
class PressureFlush {
 public:
  enum class State { None, Pause, Repressurizing, DirectDecay, Finished, Uncertain };
  State state = State::None;
  uint32_t shutdown_ms = 0;  // Applicable only outside None.
  int32_t delay_ms = -1, confirmation_ms = -1;
  float trough = NAN, rebound = NAN;  // psi

  // Start on the first qualifying shutdown sample, independently of the
  // later peak. Call on the sampler loop with actual elapsed milliseconds.
  void begin(uint32_t attempt_ms) {
    state = State::Pause;
    shutdown_ms = attempt_ms;
  }

  void observe(float psi, uint32_t ms, const PressureSettings &settings) {
    if (state == State::Repressurizing) {
      if (psi <= settings.idle) state = State::Finished;
      return;
    }
    if (state != State::Pause) return;
    // Missing even part of the dip can hide a return to idle. Do not join
    // observations from opposite sides of a break into a flush signature.
    if (!std::isfinite(psi) || ms - previous_ms_ > 150 || ms > 20000) {
      state = State::Uncertain;
      return;
    }
    previous_ms_ = ms;
    if (!std::isfinite(trough) || psi < trough) trough = psi;
    if (psi <= settings.idle) {
      state = State::DirectDecay;
      return;
    }
    if (candidate_ms_ && ms > candidate_ms_ && ms - candidate_ms_ <= 5000 &&
        psi >= settings.flush_confirmation) {
      state = State::Repressurizing;
      delay_ms = candidate_ms_;
      confirmation_ms = ms;
      rebound = candidate_psi_;
      return;
    }
    // An expired candidate cannot slide forward along a plateau. Require
    // a fresh dip before considering another rise.
    if (candidate_ms_ && psi <= settings.flush_dip && psi - trough < 10) candidate_ms_ = 0;
    if (!candidate_ms_ && trough <= settings.flush_dip && psi - trough >= 10 &&
        psi >= settings.flush_rebound) {
      candidate_ms_ = ms;
      candidate_psi_ = psi;
    }
    if (ms == 20000) state = State::Uncertain;
  }

 private:
  uint32_t previous_ms_ = 0, candidate_ms_ = 0;
  float candidate_psi_ = NAN;
};

}  // namespace water_monitor
