#pragma once

#include "pressure_flush.h"
#include "pressure_recognition.h"
#include "pressure_shutdown.h"
#include "reporting_gate.h"

namespace water_monitor {

struct PressureReading {
  float psi;
  bool publish;
  PressureStartup::Event event;
};

// One instance per 0–100 psi transmitter. Feed each 120 ohm shunt reading in
// volts and its monotonic time in ms. NaN means unavailable, including timeout.
// Raw voltage and current diagnostics bypass this zero latch.
class PressureLoop {
 public:
  PressureReading update(float volts, uint32_t now) {
    const bool was_zero = at_zero_;
    float psi = NAN;
    if (!std::isfinite(volts) || volts < kMinimumV || volts > kFullScaleV) {
      // Do not carry zero through a disconnected loop or a missing sample.
      at_zero_ = false;
    } else {
      if (volts <= kZeroV) {
        at_zero_ = true;
      } else if (volts >= kReleaseV) {
        at_zero_ = false;
      }
      // The ADC steps in 125 uV. Round to whole uV before subtracting so
      // 576 mV maps to exactly 5 psi even with fused multiply-subtract.
      const float microvolts = std::round(volts * 1000000.0f);
      psi = at_zero_ ? 0.0f : (microvolts - 480000.0f) / 19200.0f;
    }
    latest_psi_ = psi;
    sampled_at_ = now;
    const auto event = startup_.record(psi, now, flush_.state == PressureFlush::State::Pause);
    if (event == PressureStartup::Event::Started) {
      attempt_ = settings_;
      flush_ = {};
    }
    recognition_.update(startup_, event, attempt_, now);
    const bool running = recognition_.state == StartupRecognition::State::Running;
    const bool was_shutdown = shutdown_.active();
    const bool trigger = shutdown_.record(psi, now, running ? startup_.number() : 0, attempt_);
    if (trigger) {
      flush_.begin(startup_.elapsed_ms(now));
    } else {
      flush_.observe(psi, shutdown_.elapsed_ms(now), attempt_);
    }
    const bool valid = std::isfinite(psi);
    // Preserve immediate fault, recovery, and zero transitions. During a
    // capture, use elapsed slots so jitter cannot accumulate or cause replay.
    const bool transition = !reported_ || valid != last_valid_ || was_zero != at_zero_;
    // Use one clock during overlap. Finishing the startup summary should
    // not inject an extra live sample into a shutdown slot.
    const bool burst = startup_.active() || shutdown_.active();
    const uint32_t slot = (shutdown_.active() ? shutdown_.elapsed_ms(now) :
                                                startup_.elapsed_ms(now)) / 100;
    const bool boundary = trigger || was_shutdown != shutdown_.active() ||
                          (!shutdown_.active() && event != PressureStartup::Event::None);
    const bool force = transition || (valid && (boundary || (burst && slot != last_slot_)));
    // Outside the burst, leave the 1 psi / 60 s policy at its previous
    // maximum normal reporting rate of 1 Hz, even during pressure oscillation.
    const bool publish = (force || (!burst && now - last_report_ >= 1000)) &&
                         gate_.should_publish(psi, now, force);
    if (publish) {
      reported_ = true;
      last_valid_ = valid;
      last_report_ = now;
      last_slot_ = slot;
    }
    return {psi, publish, event};
  }

  const PressureStartup &startup() const { return startup_; }
  const PressureShutdown &shutdown() const { return shutdown_; }
  const PressureFlush &flush() const { return flush_; }
  const StartupRecognition &recognition() const { return recognition_; }
  // Call on the sampler loop only when the combined refill detector
  // witnesses the return to idle after filling without a startup trace.
  void allow_recovered_retry() { startup_.allow_recovered_retry(latest_psi_, sampled_at_); }

  // Edit on the sampler loop. Each new rise freezes its own settings.
  PressureSettings &settings() { return settings_; }
  const PressureSettings &settings() const { return settings_; }
  // Frozen at the last witnessed rise. Read on the sampler loop only
  // for a nonzero startup number, including after a pressure gap.
  const PressureSettings &attempt_settings() const { return attempt_; }

  // Check the just-sampled conversion against the current attempt's frozen
  // shutdown limit. Invalid pressure cannot establish a low return.
  bool at_shutdown_low() const { return latest_psi_ <= attempt_.idle; }

  // Read on the sampler's loop. A held HA value may be almost a minute old.
  // Consider the local pressure unknown after three missed 50 ms intervals.
  static constexpr uint32_t kFreshMs = 150;
  float latest_psi(uint32_t now) const {
    return now - sampled_at_ <= kFreshMs ? latest_psi_ : NAN;
  }

 private:
  // Compare in volts to avoid rounding at exact ADC thresholds. Lower and
  // release limits are application tolerances, not transmitter fault codes.
  static constexpr float kMinimumV = 0.468f;    // 3.90 mA
  static constexpr float kZeroV = 0.480f;       // 4.00 mA
  static constexpr float kReleaseV = 0.486f;    // 4.05 mA
  static constexpr float kFullScaleV = 2.400f;  // 20.00 mA
  bool at_zero_ = false;
  float latest_psi_ = NAN;
  uint32_t sampled_at_ = 0;
  bool reported_ = false, last_valid_ = false;
  uint32_t last_report_ = 0, last_slot_ = 0;
  PressureStartup startup_;
  PressureShutdown shutdown_;
  PressureFlush flush_;
  PressureSettings settings_, attempt_;
  StartupRecognition recognition_;
  NumericReportGate gate_{60000, 1.0f};
};

// The sampler and the read-only API action run on the same ESPHome loop.
inline PressureLoop &pressure_loop() {
  static PressureLoop loop;
  return loop;
}

}  // namespace water_monitor
