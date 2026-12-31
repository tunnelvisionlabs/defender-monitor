#pragma once

#include "refill_cycle.h"
#include "water_demand.h"

namespace water_monitor {

enum class RefillReason { Unknown, None, AwaitingStart, FailedToStart, StoppedBeforeFull };

inline const char *refill_reason_name(RefillReason reason) {
  switch (reason) {
    case RefillReason::None: return "none";
    case RefillReason::AwaitingStart: return "awaiting_start";
    case RefillReason::FailedToStart: return "failed_to_start";
    case RefillReason::StoppedBeforeFull: return "stopped_before_full";
    default: return "unknown";
  }
}

struct WatchResult {
  std::optional<bool> requested, overdue;
  RefillReason reason = RefillReason::Unknown;
  double remaining_s = NAN;  // Whole seconds rounded up, absent without a supported deadline.
};

// Run on the local loop after updating the cycle from the same observations.
// The elapsed clock advances only between supported samples. The earliest
// watch wins, and only sustained recovery or completion can cancel a watch.
class RefillWatch {
  using Reason = RefillReason;

 public:
  CalibrationNumber start{0, 0, 10000, 10};  // US gallons, zero disables supervision.
  CalibrationNumber start_grace{120, 1, 3600, 1}, interruption_grace{20, 1, 3600, 1};

  const WatchResult &result() const { return result_; }
  // A historical completion cannot make either live flag known.
  bool live() const { return supported_ && requested_.has_value(); }
  // US gallons at the latest filtered report. An edit takes effect
  // together with the low-level decision, never partway through a report.
  double effective_start_gal() const { return start_gal_; }

  RefillProgress progress() const {
    if (!supported_ || !requested_) return RefillProgress::Unverified;
    if (latched_) return RefillProgress::Overdue;
    if (interrupted_) return RefillProgress::InterruptionGrace;
    if (!*requested_) return RefillProgress::Clear;
    return due_ ? RefillProgress::Pending : RefillProgress::Unverified;
  }

  void update(uint64_t now, const PressureDiagnostics &diag, const RefillCycle &cycle,
              const TankLevel &level) {
    const auto &run = cycle.result();
    const auto sampled = diag.last_sample_ms();
    const bool fresh = level.observed_at_ms && level.observed_at_ms != observation_;
    const bool geometry = level.revision != revision_;
    const bool gap = geometry || level.series != series_ ||
                     sampled - last_pressure_ > PressureLoop::kFreshMs;
    // If the next pass brings a later event, settle the stop first. The
    // elapsed clock and grace settings are still those of the low return.
    if (pending_ && run.endpoint_ms &&
        (sampled != *run.endpoint_ms || level.observed_at_ms != run.endpoint_ms)) {
      seen_endpoint_ = run.endpoint_ms;
      if (supported_) {
        accept_endpoint(run);
        stop_pending_ = run.outcome == RefillOutcome::Interrupted && !pending_->off;
        if (run.outcome == RefillOutcome::Interrupted && pending_->off)
          interrupt(run, pending_->grace);
      }
    }
    const double grace = pending_ && pending_->off ? pending_->grace : interruption_grace.value();
    pending_.reset();
    if (geometry) awaiting_level_ = true;
    if (fresh) {
      start_gal_ = start.value();
      awaiting_level_ = false;
    }
    const bool valid = !awaiting_level_ && level.observed_at_ms &&
        std::isfinite(level.available_gallons) && start_gal_ > 0 && start_gal_ < cycle.high_gallons() &&
        now - sampled <= PressureLoop::kFreshMs && run.state != OperatingState::Unknown;
    const auto at = std::max(sampled, level.observed_at_ms.value_or(0));
    const bool continuous = valid && supported_ && !gap;
    if (continuous) elapsed_ += at - last_;
    if (!valid || gap) {
      // The pump may have stopped while a source was missing. Resume an
      // existing deadline as-is, but never join a pre-gap stop to a later
      // low reading to manufacture a short interruption deadline.
      if (stop_pending_ && requested_.value_or(false) && !due_) watch_after_gap_ = true;
      if (run.outcome == RefillOutcome::Interrupted) interrupted_at_ = run.endpoint_ms;
    }
    // A tied radar report can establish the endpoint on a later pass
    // without a new conversion. Consume even an unsupported stop once.
    const bool new_endpoint = run.endpoint_ms && run.endpoint_ms != seen_endpoint_;
    if (new_endpoint) seen_endpoint_ = run.endpoint_ms;
    const bool completion = new_endpoint && run.outcome == RefillOutcome::Completed;

    // Remember what a later gap could hide. An outstanding request can
    // outlive an ambiguous but witnessed stop. A gap during idle cannot
    // turn that request into an overdue refill above the start level.
    if (valid && !cycle.pending_stop()) {
      if (new_endpoint) accept_endpoint(run);
      stop_pending_ = run.state == OperatingState::Running ||
                      (run.outcome == RefillOutcome::Interrupted && !cycle.off());
    }
    supported_ = valid;
    last_ = at;
    last_pressure_ = sampled;
    revision_ = level.revision;
    series_ = level.series;
    observation_ = level.observed_at_ms;

    // Until a break, count time from the actual rise. A recovery after
    // lost support needs a full 15 seconds of freshly confirmed running.
    const bool attempt = attempt_ != diag.attempt();
    attempt_ = diag.attempt();
    if (!continuous || attempt) recovery_start_.reset();
    if (valid && attempt && diag.phase() == PressureDiagnostics::Phase::Starting)
      recovery_start_ = diag.rise_ms();
    if (valid && run.sustained && !recovery_start_) recovery_start_ = sampled;
    if (!run.sustained && run.state != OperatingState::Starting &&
        run.state != OperatingState::Running) recovery_start_.reset();

    if (!valid) {
      result_ = {};
      if (requested_.value_or(false)) result_.requested = true;
      if (latched_) result_ = {true, true, reason_, 0};
      return;
    }

    // Wait for a possible tied level before acting on this stop, but
    // always account for elapsed time and any break in recovery above.
    if (cycle.pending_stop()) {
      pending_ = PendingStop{cycle.off(), grace};
      return;
    }
    if (!completion) {
      const bool recovered = run.sustained && recovery_start_ && sampled - *recovery_start_ >= 15000;
      if (recovered || (run.recovered && run.outcome == RefillOutcome::InProgress)) {
        resolve(true);
      } else {
        if (!requested_.value_or(false) && run.high_idle) resolve(false);
        // Sustained filling leaves Requested on without a timer. An
        // inconclusive stop cannot excuse a later low level indefinitely.
        if (!due_ && !latched_ && level.available_gallons <= start_gal_ &&
            !cycle.awaiting_surge_level(now))
          arm(start_grace.value(), Reason::AwaitingStart);
        if (cycle.off() && run.outcome == RefillOutcome::Interrupted && run.endpoint_ms &&
            run.endpoint_ms != interrupted_at_)
          interrupt(run, grace);
        if (watch_after_gap_ && cycle.off() && !due_)
          arm(start_grace.value(), Reason::AwaitingStart);
      }
    }

    if (due_ && elapsed_ >= *due_) {
      // Radar can also run first. A completion at this exact deadline
      // must win before the alarm becomes visible even for one pass.
      if (!latched_ && elapsed_ == *due_ && run.sustained &&
          level.observed_at_ms == now && sampled < now) return;
      latched_ = true;
      if (reason_ == Reason::AwaitingStart) reason_ = Reason::FailedToStart;
    }
    result_ = {};
    if (requested_) {
      result_ = {requested_, latched_, reason_, NAN};
      if (due_) result_.remaining_s = latched_ ? 0 : (*due_ - elapsed_ + 999) / 1000;
    }
  }

  // Republish only changed values, including changes to unknown. The
  // native API also reads these local states on client reconnect.
  template<typename Binary, typename Text, typename Sensor>
  void publish(Binary &requested, Binary &overdue, Text &reason, Sensor &remaining) const {
    auto flag = [](Binary &sensor, std::optional<bool> value) {
      if (!value) {
        if (sensor.has_state()) sensor.invalidate_state();
      } else if (!sensor.has_state() || sensor.state != *value) {
        sensor.publish_state(*value);
      }
    };
    flag(requested, result_.requested);
    flag(overdue, result_.overdue);
    const auto *label = refill_reason_name(result_.reason);
    if (!reason.has_state() || reason.state != label) reason.publish_state(label);
    const float value = result_.remaining_s;
    if (!remaining.has_state() || (remaining.state != value &&
        !(std::isnan(value) && std::isnan(remaining.state)))) remaining.publish_state(value);
  }

 private:
  struct PendingStop {
    bool off;
    double grace;
  };

  // A tied report establishes a request but only completion or a strictly
  // earlier recovery can cancel an existing deadline or alarm.
  void accept_endpoint(const CycleResult &run) {
    if (run.outcome == RefillOutcome::Completed)
      resolve(false);
    else if (run.recovered && (run.recovered_at_ms < *run.endpoint_ms || (!due_ && !latched_)))
      resolve(true);
  }

  void interrupt(const CycleResult &run, double grace) {
    interrupted_at_ = run.endpoint_ms;
    interrupted_ = true;
    arm(grace, Reason::StoppedBeforeFull);
  }

  void resolve(bool filling) {
    requested_ = filling;
    latched_ = interrupted_ = watch_after_gap_ = false;
    reason_ = Reason::None;
    due_.reset();
  }

  // A later deadline can never become relevant because both clear
  // together. An interruption wins a tie but cannot change a latched cause.
  void arm(double seconds, Reason reason) {
    requested_ = true;
    watch_after_gap_ = false;
    const auto deadline = elapsed_ + static_cast<uint64_t>(seconds) * 1000;
    if (latched_ || (due_ && *due_ < deadline)) return;
    due_ = deadline;
    reason_ = reason;
  }

  WatchResult result_;
  std::optional<PendingStop> pending_;
  std::optional<bool> requested_;
  Reason reason_ = Reason::Unknown;
  std::optional<uint64_t> due_, recovery_start_, seen_endpoint_, interrupted_at_, observation_;
  uint64_t elapsed_ = 0, last_ = 0, last_pressure_ = 0;
  uint32_t attempt_ = 0, revision_ = 0, series_ = 0;
  double start_gal_ = 0;
  bool supported_ = false, awaiting_level_ = false, latched_ = false, interrupted_ = false;
  bool stop_pending_ = false, watch_after_gap_ = false;
};

inline RefillWatch &refill_watch() {
  static RefillWatch watch;
  return watch;
}

}  // namespace water_monitor
