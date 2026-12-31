#pragma once

#include "tank_rate.h"

namespace water_monitor {

inline const char *rate_method_name(RateMethod method) {
  switch (method) {
    case RateMethod::Recent: return "recent";
    case RateMethod::Steady: return "steady";
    case RateMethod::Extended: return "extended";
    case RateMethod::QuietIdle: return "quiet_idle";
    default: return "no_estimate";
  }
}

inline const char *rate_evidence_name(RateEvidence evidence) {
  switch (evidence) {
    case RateEvidence::CurrentPhase: return "current_phase";
    case RateEvidence::CrossesTransition: return "crosses_transition";
    case RateEvidence::PhaseUnknown: return "phase_unknown";
    case RateEvidence::QuietIdle: return "quiet_idle";
    case RateEvidence::Collecting: return "collecting";
    default: return "source_unavailable";
  }
}

// Drain the latest local snapshots after scheduled conversions on each
// ESPHome loop. Order distinct events by uptime, combining simultaneous
// changes in one update. No timer tick or client message supplies a sample.
class RateMonitor {
 public:
  bool poll(uint64_t now, const TankLevel &level, RatePhase phase, uint32_t attempt,
            uint64_t phase_at, bool quiet_eligible, bool reevaluate = false) {
    const bool reset = !initialized_ || now < evaluated_ || now - evaluated_ > 150000;
    const bool changed = phase != phase_ || attempt != attempt_;
    const bool new_level = level.observed_at_ms != level_.observed_at_ms ||
                           level.series != level_.series || level.revision != level_.revision;
    const bool tick = now / 1000 != evaluated_ / 1000;
    if (!reevaluate && !reset && !changed && !new_level && !tick && quiet_eligible == quiet_)
      return false;

    const auto at = level.observed_at_ms.value_or(now);
    // Use the edit time for a recalculation from an older observation.
    const auto level_time = (!initialized_ || !reset) && at >= evaluated_ && at <= now ? at : now;
    // A stale conversion means loss is known now, not at the old sample.
    if (phase_at > now || (initialized_ && (reset || phase_at <= evaluated_))) phase_at = now;

    if (changed && new_level && phase_at < level_time)
      rate_.update(phase_at, phase, attempt, quiet_eligible, level_);
    if (changed && new_level && level_time < phase_at)
      rate_.update(level_time, phase_, attempt_, quiet_, level);
    const auto event_time = changed && new_level ? std::max(phase_at, level_time) :
                            changed ? phase_at : new_level ? level_time : now;
    result_ = rate_.update(event_time, phase, attempt, quiet_eligible, level);
    if (event_time < now) result_ = rate_.update(now, phase, attempt, quiet_eligible, level);

    initialized_ = true;
    evaluated_ = now;
    phase_ = phase;
    attempt_ = attempt;
    quiet_ = quiet_eligible;
    level_ = level;
    return true;
  }

  const RateResult &result() const { return result_; }

  // Each entity changes independently. Explicit NaN clears an old numeric
  // reading. Do not repeat an unchanged sensor just to publish age.
  template<typename Sensor, typename Text>
  void publish(Sensor &rate, Sensor &window, Sensor &age, Text &method, Text &evidence) const {
    auto number = [](Sensor &sensor, float value) {
      if (!sensor.has_state() || (sensor.state != value &&
          !(std::isnan(sensor.state) && std::isnan(value)))) sensor.publish_state(value);
    };
    auto label = [](Text &sensor, const char *value) {
      if (!sensor.has_state() || sensor.state != value) sensor.publish_state(value);
    };
    number(rate, result_.gpm);
    number(window, result_.span_s);
    number(age, result_.age_s);
    label(method, rate_method_name(result_.method));
    label(evidence, rate_evidence_name(result_.evidence));
  }

 private:
  TankRate rate_;
  RateResult result_;
  TankLevel level_;
  uint64_t evaluated_ = 0;
  RatePhase phase_ = RatePhase::Unknown;
  uint32_t attempt_ = 0;
  bool initialized_ = false, quiet_ = false;
};

}  // namespace water_monitor
