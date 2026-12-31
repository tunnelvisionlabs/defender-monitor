#pragma once

#include "pressure_settings.h"
#include "pressure_startup.h"

namespace water_monitor {

// Inference for the current startup number, independent of trace coverage.
// Offsets use the observed rise as zero, with -1 for unavailable evidence.
class StartupRecognition {
 public:
  enum class State { Waiting, Starting, Engaged, EarlyCollapse, FaultSurge, Running, Uncertain };
  State state = State::Waiting;
  int32_t engagement_ms = -1;
  int32_t onset_ms = -1;
  int32_t confirmed_ms = -1;

  // Called on the sampler loop after recording each conversion. Read only
  // the current trace, which already holds the short lookbacks we need.
  void update(const PressureStartup &capture, PressureStartup::Event event,
              const PressureSettings &settings, uint32_t now) {
    if (event == PressureStartup::Event::Started) {
      *this = {};
      state = State::Starting;
    }
    if (state == State::Waiting || confirmed_ms >= 0) return;
    if (!capture.active()) {
      state = State::Uncertain;
      return;
    }
    const auto ms = static_cast<int32_t>(capture.elapsed_ms(now));
    const auto &sample = capture.point(capture.size() - 1);
    const float psi = sample.psi;
    // A full buffer must not make us process its last stored reading again.
    if (sample.offset_ms != ms || !std::isfinite(psi)) {
      break_sequence();
      return;
    }
    const bool high_pair = high_ms_ >= 0 && ms - high_ms_ <= 350 && psi >= settings.fault_surge;
    if (ms - previous_ms_ > 150 && !high_pair) break_sequence();
    previous_ms_ = ms;
    if (ms < 4000) {
      if (pressurized_ && psi <= settings.collapse) {
        decide(State::EarlyCollapse, ms, ms);
      }
      pressurized_ |= psi >= settings.minimum;
      return;
    }

    if (engagement_ms < 0) {
      if (ms > 6000) {
        state = State::Uncertain;
      } else if (psi <= settings.engagement_max &&
                 baseline(capture, 600, [&](float p) {
                   return p >= settings.minimum && p - psi >= settings.drop;
                 })) {
        state = State::Engaged;
        engagement_ms = ms;
        before_rise_ = sample;
        trough_ = psi;
      }
      return;
    }

    if (psi < trough_) trough_ = psi;
    if (ms < 6000) return;
    if (ms <= 8000) {
      // A return to baseline ends this step. Only observations from
      // that return onward may support a new rise. Expiry alone must
      // never restart the deadline on a continuing multi-step surge.
      if (rise_ms_ >= 0 && psi <= before_rise_.psi) {
        rise_ms_ = high_ms_ = -1;
        before_rise_ = sample;
      } else if (rise_ms_ < 0) {
        const auto *prior = baseline(capture, 250, [&](float p) { return psi - p >= 5; });
        if (prior && prior->offset_ms >= before_rise_.offset_ms) {
          before_rise_ = *prior;
          rise_ms_ = ms;
        }
      }
      if (rise_ms_ >= 0 && ms - rise_ms_ <= 1000) {
        if (high_ms_ >= 0 && ms > high_ms_ && high_pair) {
          decide(State::FaultSurge, before_rise_.offset_ms, ms);
          return;
        }
        high_ms_ = psi >= settings.fault_surge ? ms : -1;
      } else {
        high_ms_ = -1;
      }
    }
    if (ms >= 8000) observe_recovery(psi, ms, settings);
  }

 private:
  // Use the closest supporting sample. A baseline can precede the start
  // of the endpoint window, but never straddle a failed or missed reading.
  template<typename Predicate>
  static const PressurePoint *baseline(const PressureStartup &capture, int32_t window,
                                       Predicate matches) {
    size_t i = capture.size() - 1;
    const int32_t end = capture.point(i).offset_ms;
    while (i > 0) {
      const auto &p = capture.point(i - 1);
      if (p.offset_ms < 0 || end - p.offset_ms > window ||
          capture.point(i).offset_ms - p.offset_ms > 150 || !std::isfinite(p.psi)) break;
      if (p.offset_ms < end && matches(p.psi)) return &p;
      --i;
    }
    return nullptr;
  }

  void break_sequence() {
    pressurized_ = false;
    rise_ms_ = high_ms_ = stable_ms_ = -1;
    state = State::Uncertain;
  }

  void observe_recovery(float psi, int32_t ms, const PressureSettings &settings) {
    // Require a recovered band after the entire surge window. A deep dip
    // or a single high sample cannot demonstrate sustained operation.
    if (psi < settings.minimum || psi - trough_ < 5) {
      stable_ms_ = -1;
      return;
    }
    if (stable_ms_ < 0 || psi - low_ > 3 || high_ - psi > 3) {
      stable_ms_ = ms;
      low_ = high_ = psi;
    }
    if (psi < low_) low_ = psi;
    if (psi > high_) high_ = psi;
    if (ms - stable_ms_ >= 1000) decide(State::Running, stable_ms_, ms);
  }

  void decide(State outcome, int32_t onset, int32_t confirmed) {
    state = outcome;
    onset_ms = onset;
    confirmed_ms = confirmed;
  }

  bool pressurized_ = false;
  PressurePoint before_rise_{};
  int32_t previous_ms_ = 0, rise_ms_ = -1, high_ms_ = -1, stable_ms_ = -1;
  float trough_ = NAN, low_ = NAN, high_ = NAN;
};

}  // namespace water_monitor
