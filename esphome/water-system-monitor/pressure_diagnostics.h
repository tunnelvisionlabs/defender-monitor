#pragma once

#include <ArduinoJson.h>
#include <cstdio>

#include "pressure_loop.h"
#include "rate_phase.h"

namespace water_monitor {

// One local view shared by native API entities and the read-only action.
// Call begin once per boot and update after every conversion on the sampler
// loop, even without subscribers. Use 64-bit uptime in ms for phase age.
class PressureDiagnostics {
  using Startup = StartupRecognition::State;
  using Flush = PressureFlush::State;

 public:
  enum class Phase { Unknown, Idle, Starting, Engaged, Running, Failed, Pause, Repressurizing };

  void begin(uint32_t boot_id, uint64_t uptime_ms) {
    *this = {};
    boot_id_ = boot_id;
    std::snprintf(boot_, sizeof boot_, "%08lX", static_cast<unsigned long>(boot_id));
    since_ = uptime_ms;
  }

  // Read on the sampler loop. Attempt zero means no start since boot. Use
  // the timestamped overload between conversions to reject stale pressure.
  uint32_t attempt() const { return attempt_; }
  // Coherent local values at last_sample_ms(), including valid pressure
  // with an unresolved phase. Rise is uptime in ms for a nonzero attempt.
  uint32_t boot_id() const { return boot_id_; }
  uint64_t rise_ms() const { return rise_ms_; }
  Phase phase() const { return phase_; }
  float sample_psi() const { return psi_; }  // NaN before sampling or on failure.
  // Uptime of the last attempted conversion, including invalid samples.
  // Zero before sampling begins.
  uint64_t last_sample_ms() const { return last_sample_; }
  RatePhase rate_phase() const { return rate_phase_; }
  RatePhase rate_phase(uint64_t uptime_ms) const {
    return uptime_ms - last_sample_ <= PressureLoop::kFreshMs ? rate_phase_ : RatePhase::Unknown;
  }

  // True on the first reading and when public diagnostics change. A low
  // return can change rate_phase() even when update returns false.
  // Recording can finish long after a decision. Only then does the retained
  // summary advance, alongside the original Last Pressure Startup entities.
  bool update(const PressureLoop &loop, const PressureReading &reading, uint64_t uptime_ms) {
    const auto &capture = loop.startup();
    const auto &startup = loop.recognition();
    const auto &flush = loop.flush();
    const Phase phase = current_phase(loop, reading.psi, uptime_ms);
    rate_phase_ = local_rate_phase(phase, loop);
    last_sample_ = uptime_ms;
    psi_ = reading.psi;
    if (reading.event == PressureStartup::Event::Started) rise_ms_ = uptime_ms;
    if (initialized_ && phase == phase_ && startup.state == startup_ && flush.state == flush_ &&
        reading.event == PressureStartup::Event::None) return false;
    initialized_ = true;
    if (phase != phase_) since_ = uptime_ms;
    phase_ = phase;
    attempt_ = capture.number();
    startup_ = startup.state;
    flush_ = flush.state;
    if (reading.event == PressureStartup::Event::Finished) {
      summary_attempt_ = attempt_;
      summary_result_ = startup_;
      complete_ = capture.summary().complete;
    }
    engagement_ = startup.engagement_ms;
    onset_ = startup.onset_ms;
    confirmed_ = startup.confirmed_ms;
    shutdown_ = flush_ != Flush::None ? static_cast<int64_t>(flush.shutdown_ms) :
                startup_ == Startup::FaultSurge ? onset_ : -1;
    delay_ = flush.delay_ms;
    confirmation_ = flush.confirmation_ms;
    rebound_ = flush.rebound;
    return true;
  }

  // Publish only changed fields. Missing scalar readings clear to NaN,
  // including on a new attempt. Keep the phase last for display clients.
  template<typename Text, typename Sensor>
  void publish(Text *boot, Text *phase, Text *result, Text *summary, Text *shutdown,
               Sensor *number, Sensor *since, Sensor *engagement, Sensor *onset,
               Sensor *confirmed, Sensor *stop, Sensor *delay, Sensor *confirmation,
               Sensor *rebound) const {
    auto label = [](Text *entity, const char *value) {
      if (!entity->has_state() || entity->state != value) entity->publish_state(value);
    };
    auto measure = [](Sensor *entity, float value) {
      if (!entity->has_state() || (entity->state != value &&
          !(std::isnan(entity->state) && std::isnan(value)))) entity->publish_state(value);
    };
    label(boot, boot_);
    measure(number, summary_attempt_ ? static_cast<float>(summary_attempt_) : NAN);
    label(summary, outcome(summary_result_));
    measure(engagement, seconds(engagement_));
    measure(onset, seconds(onset_));
    measure(confirmed, seconds(confirmed_));
    measure(stop, seconds(shutdown_));
    measure(delay, seconds(delay_));
    measure(confirmation, seconds(confirmation_));
    measure(rebound, rebound_);
    label(result, outcome(startup_));
    label(shutdown, shutdown_result());
    measure(since, seconds(since_));
    label(phase, phase_name());
  }

  // A native subscription delivers separate entities. This synchronous
  // response gives consumers one consistent sample with exact ms offsets.
  // Reading it never updates the phase clock or republishes a transition.
  void write(ArduinoJson::JsonObject root, uint64_t uptime_ms) const {
    root["boot_id"] = boot_;
    root["attempt"] = attempt_;
    root["summary_attempt"] = summary_attempt_;
    root["summary_result"] = outcome(summary_result_);
    root["capture"] = !attempt_ ? "Waiting" : summary_attempt_ != attempt_ ? "Recording" :
                      complete_ ? "Complete" : "Incomplete";
    root["phase"] = phase_name();
    root["startup_result"] = outcome(startup_);
    root["shutdown_result"] = shutdown_result();
    root["uptime_ms"] = uptime_ms;
    root["phase_since_ms"] = since_;
    root["phase_age_ms"] = uptime_ms - since_;
    auto offset = [&](const char *key, int64_t value) {
      if (value < 0) root[key] = nullptr;
      else root[key] = value;
    };
    offset("engagement_ms", engagement_);
    offset("onset_ms", onset_);
    offset("confirmed_ms", confirmed_);
    offset("shutdown_ms", shutdown_);
    offset("rebound_delay_ms", delay_);
    offset("rebound_confirmation_ms", confirmation_);
    if (std::isfinite(rebound_)) root["rebound_psi"] = rebound_;
    else root["rebound_psi"] = nullptr;
  }

 private:
  static float seconds(int64_t ms) { return ms >= 0 ? ms / 1000.0f : NAN; }

  Phase current_phase(const PressureLoop &loop, float psi, uint64_t uptime_ms) const {
    if (!std::isfinite(psi)) return Phase::Unknown;
    const auto flush = loop.flush().state;
    const auto startup = loop.recognition().state;
    if (loop.startup().armed() && flush != Flush::Pause && flush != Flush::Repressurizing) {
      return Phase::Idle;
    }
    // A gap can hide a stop or restart. Historical outcomes survive it,
    // but cannot by themselves restore a live phase. A new supported
    // decision (including the 350 ms high pair) can establish one.
    if (startup == startup_ && flush == flush_) {
      return uptime_ms - last_sample_ > PressureLoop::kFreshMs ? Phase::Unknown : phase_;
    }
    switch (flush) {
      case Flush::Pause: return Phase::Pause;
      case Flush::Repressurizing: return Phase::Repressurizing;
      case Flush::DirectDecay:
      case Flush::Finished: return Phase::Idle;
      case Flush::Uncertain: return Phase::Unknown;
      case Flush::None: break;
    }
    switch (startup) {
      case Startup::Starting: return Phase::Starting;
      case Startup::Engaged: return Phase::Engaged;
      case Startup::Running: return Phase::Running;
      case Startup::EarlyCollapse:
      case Startup::FaultSurge: return Phase::Failed;
      default: return Phase::Unknown;
    }
  }

  RatePhase local_rate_phase(Phase phase, const PressureLoop &loop) const {
    switch (phase) {
      case Phase::Idle: return RatePhase::Off;
      case Phase::Starting: return RatePhase::Starting;
      case Phase::Engaged: return RatePhase::Engaged;
      case Phase::Running: return RatePhase::Running;
      case Phase::Pause:
      case Phase::Repressurizing: return RatePhase::Shutdown;
      case Phase::Failed:
        // An early collapse is itself a low return. A fault surge must
        // first be confirmed, then reach low pressure on a later reading.
        // Keep that off interval through the eventual public Idle label.
        if (loop.recognition().state == Startup::EarlyCollapse ||
            (phase_ == Phase::Failed && (rate_phase_ == RatePhase::Off || loop.at_shutdown_low()))) {
          return RatePhase::Off;
        }
        return RatePhase::Failed;
      default: return RatePhase::Unknown;
    }
  }

  const char *phase_name() const {
    switch (phase_) {
      case Phase::Idle: return "Idle";
      case Phase::Starting: return "Starting";
      case Phase::Engaged: return "Engaged";
      case Phase::Running: return "Running";
      case Phase::Failed: return "Failed startup";
      case Phase::Pause: return "Shutdown pause";
      case Phase::Repressurizing: return "Repressurizing";
      default: return "Unknown";
    }
  }

  static const char *outcome(Startup state) {
    switch (state) {
      case Startup::Waiting: return "Waiting";
      case Startup::Starting:
      case Startup::Engaged: return "In progress";
      case Startup::EarlyCollapse: return "Early collapse";
      case Startup::FaultSurge: return "Fault surge";
      case Startup::Running: return "Running";
      default: return "Uncertain";
    }
  }

  const char *shutdown_result() const {
    switch (flush_) {
      case Flush::None: return "None";
      case Flush::Pause: return "Pending";
      case Flush::Repressurizing: return "Rebound";
      case Flush::DirectDecay: return "Direct decay";
      case Flush::Finished: return "Finished";
      default: return "Uncertain";
    }
  }

  char boot_[9]{};
  bool initialized_ = false, complete_ = false;
  uint64_t since_ = 0, last_sample_ = 0, rise_ms_ = 0;
  uint32_t boot_id_ = 0, attempt_ = 0, summary_attempt_ = 0;
  float psi_ = NAN;
  Phase phase_ = Phase::Unknown;
  RatePhase rate_phase_ = RatePhase::Unknown;
  Startup startup_ = Startup::Waiting, summary_result_ = Startup::Waiting;
  Flush flush_ = Flush::None;
  int32_t engagement_ = -1, onset_ = -1, confirmed_ = -1;
  int64_t shutdown_ = -1;
  int32_t delay_ = -1, confirmation_ = -1;
  float rebound_ = NAN;
};

inline PressureDiagnostics &pressure_diagnostics() {
  static PressureDiagnostics diagnostics;
  return diagnostics;
}

}  // namespace water_monitor
