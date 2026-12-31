#pragma once

#include "pressure_diagnostics.h"
#include "radar_reporting.h"
#include "refill_levels.h"
#include "tank_volume.h"

namespace water_monitor {

enum class OperatingState { Unknown, Idle, Starting, Running, Fault, WaitingForFlush, Flushing };

struct CycleResult {
  OperatingState state = OperatingState::Unknown;
  RefillOutcome outcome = RefillOutcome::Unknown;
  // Local uptime at the trigger or estimated failure, available only
  // after confirmation. An observed run without a rise has no start time.
  std::optional<uint64_t> endpoint_ms;
  bool recovered = false, sustained = false, high_idle = false;
  // When recovered, uptime of the level that first proved filling. It
  // can precede the endpoint even when both are reported in one pass.
  uint64_t recovered_at_ms = 0;
};

inline const char *operating_name(OperatingState state) {
  switch (state) {
    case OperatingState::Idle: return "idle";
    case OperatingState::Starting: return "starting";
    case OperatingState::Running: return "running";
    case OperatingState::Fault: return "fault";
    case OperatingState::WaitingForFlush: return "waiting_for_flush";
    case OperatingState::Flushing: return "flushing";
    default: return "unknown";
  }
}

inline const char *outcome_name(RefillOutcome outcome) {
  switch (outcome) {
    case RefillOutcome::InProgress: return "in_progress";
    case RefillOutcome::Completed: return "completed";
    case RefillOutcome::Interrupted: return "interrupted";
    default: return "unknown";
  }
}

// One instance per monitor. Run synchronously after each sampler pass, even
// with no client, using uptime in ms. Borrow result() until the next pass.
// Only a real filtered report can supply another endpoint observation.
class RefillCycle {
  using Phase = PressureDiagnostics::Phase;
  using State = OperatingState;
  using Outcome = RefillOutcome;
  using Flush = PressureFlush::State;

 public:
  CalibrationNumber full{0, 0, 10000, 10}, tolerance{3, 0, 100, 10};

  const CycleResult &result() const { return result_; }

  // US gallons. Freeze the accepted threshold at the start of an attempt.
  double high_gallons() const {
    const bool in_attempt = active_ || pending_stop_ || (attempt_ && can_recover_);
    return in_attempt || (sample_ && result_.endpoint_ms == sample_) ? high_ : threshold();
  }

  // A fault can mask the low return in the displayed operating state.
  // A recovered shutdown uses its own frozen pressure settings.
  bool off() const { return off_; }

  // The pressure stop is known. A level stamped at that same millisecond
  // may still arrive before the next loop, so the outcome is not final.
  bool pending_stop() const { return pending_stop_; }

  // On this pass a radar report can still replace the cached level at
  // the same surge timestamp. Wait before acting on that old level.
  bool awaiting_surge_level(uint64_t now) const {
    return candidate_ && candidate_surge_ && sample_ == now && level_.observed_at_ms != sample_;
  }

  // Call after update on the same pass. A missed startup has no raw
  // pressure phase. Retire a filling fit at its observed shutdown without
  // treating the earlier rise in volume as proof of production.
  RatePhase rate_phase(const PressureDiagnostics &diag, uint64_t now) const {
    if (result_.state == State::Unknown) return RatePhase::Unknown;
    if (off_) return RatePhase::Off;
    if (result_.recovered)
      return pending_stop_ || result_.endpoint_ms ? RatePhase::Shutdown : RatePhase::Recovered;
    return diag.rate_phase(now);
  }

  // History must identify the settings used at the endpoint even when a
  // user has already edited the settings for the next attempt.
  double attempt_full() const { return attempt_full_; }
  double attempt_tolerance() const { return attempt_tolerance_; }

  // May enable residual retry detection on the sampler after a recovered
  // fill reaches idle. Supply the loop that produced these diagnostics.
  void update(uint64_t now, const PressureDiagnostics &diag, PressureLoop &pressure,
              const TankLevel &level) {
    if (!boot_ || *boot_ != diag.boot_id()) {
      boot_ = diag.boot_id();
      result_ = {};
      can_recover_ = true;
      active_ = engaged_ = candidate_ = pending_stop_ = false;
      attempt_ = 0;
      sample_.reset();
      lost_fill_idle_.reset();
      level_ = {};
      idle_high_.reset();
      recovered_flush_ = {};
    }
    const auto at = diag.last_sample_ms();
    const bool conversion = !sample_ || *sample_ != at;
    const bool gap = sample_ && conversion && (at < *sample_ || at - *sample_ > PressureLoop::kFreshMs);
    const auto observation = level.observed_at_ms;
    const bool fresh = observation && *observation <= now &&
                       (!level_.observed_at_ms || *observation > *level_.observed_at_ms);
    const bool geometry = level.revision != level_.revision;
    const bool series = geometry || level.series != level_.series;
    const bool lost = !supported(level);
    const bool valid = std::isfinite(diag.sample_psi()) && now - at <= PressureLoop::kFreshMs;

    // Finish the previous conversion before a later conversion or gap can
    // discard its evidence. A tied report can be consumed on a later loop.
    if (pending_stop_) {
      const auto stop = *sample_;
      if (now == stop && !fresh && !series && !lost) return;
      const bool tied = fresh && *observation == stop;
      if (tied && !series && !lost) levels_.observe(stop, level.available_gallons);
      // A calibration edit recalculates the cached distance without
      // giving it a new observation time. Date that edit by this pass.
      const bool broken = (series || lost) && (tied || now == stop);
      settle(stop, !broken);
    }
    if (full.value() != last_full_ || tolerance.value() != last_tolerance_) {
      last_full_ = full.value();
      last_tolerance_ = tolerance.value();
      idle_high_.reset();
      result_.high_idle = false;
      if (!attempt_) candidate_ = false;
    }
    if (!attempt_ && candidate_ && !(pressure.settings() == settings_)) candidate_ = false;

    // A conversion and a level can arrive in either order on the same
    // loop. A report after the trigger cannot change the frozen endpoint.
    if (gap || !valid || series || lost) {
      // A gap can hide a stop. Forget the run, but allow a completely
      // new interval of pressure and rising levels to prove filling again.
      if (active_ && (result_.recovered || gap || !valid)) {
        // A corroborated fill without a startup trace still qualifies
        // for residual retry detection. Preserve only its idle limit,
        // never a stop time or an endpoint across the gap.
        if (result_.recovered && !attempt_) lost_fill_idle_ = settings_.idle;
        can_recover_ = result_.recovered || result_.sustained;
        abandon();
      }
      levels_.reset(engagement_ms_);
      candidate_ = false;
      idle_high_.reset();
      result_.high_idle = false;
    }
    if (gap || !valid) {
      off_ = false;
      if (result_.recovered) recovered_flush_ = {};
      result_.state = State::Unknown;
      result_.sustained = false;
    }
    if (valid) {
      // A radar callback can run just ahead of a conversion in the same
      // millisecond. Settle that report once a tie is no longer possible,
      // or let the tied pressure decide whether filling was supported.
      const bool pending = candidate_ && sample_ && level_.observed_at_ms &&
                           *level_.observed_at_ms > *sample_;
      if (pending && *level_.observed_at_ms < (conversion ? at : now))
        recover_if_rising(level_, *sample_);
      const bool before = conversion && fresh && *observation < at;
      const bool between = before && !gap && sample_ && *observation >= *sample_;
      const bool covered = between && previous_high_;
      if (between) {
        accept(level);
        // A later pressure drop can end the high interval in this same
        // pass. First let the last supported report establish filling.
        if (covered) recover_if_rising(level, *sample_);
      }
      if (conversion) {
        // A tied level may arrive in a separate pass. Once the next
        // conversion arrives, an unconfirmed surge ends this candidate.
        if (candidate_surge_) candidate_ = candidate_surge_ = false;
        const bool later = fresh && *observation > at;
        const auto &current = later ? level_ : level;
        on_pressure(diag, pressure, current, fresh && *observation == at);
        if (pending && level_.observed_at_ms == at) recover_if_rising(level_, at);
      }
      if (can_recover_ && !candidate_ && radar_high_pressure(diag.sample_psi()) && !lost) {
        candidate_ = true;
        candidate_surge_ = false;
        // A gap restarts evidence collection, not a numbered attempt.
        // Only a missed startup lacks settings frozen at the rise.
        if (!attempt_) {
          settings_ = pressure.settings();
          freeze_threshold();
          rise_ = {};
          rise_.observe(diag.sample_psi(), at, true, settings_);
        }
        // A radar report can precede this conversion within one pass.
        // Keep its own time only if pressure was already supported then.
        engagement_ms_ = covered ? *observation : fresh ? std::max(*observation, at) : now;
        levels_.reset(engagement_ms_);
        if (conversion && fresh && *observation <= at) accept(level);
      }
      if (fresh && (!conversion || *observation > at)) accept(level);
      if (fresh && !before && (*observation <= at || *observation < now || candidate_surge_))
        recover_if_rising(level, at);
      // The reader publishes at most once a second. If it already reported
      // within this 150 ms pressure interval, there cannot be another report
      // at the trigger. Otherwise leave the endpoint open through this ms.
      if (pending_stop_ && (now > at || lost || at - *observation <= PressureLoop::kFreshMs))
        settle(at, !lost);
    }
    sample_ = at;
    previous_high_ = valid && radar_high_pressure(diag.sample_psi());
    level_ = level;
  }

  template<typename Text>
  void publish(Text &state, Text &outcome) const {
    const auto *s = operating_name(result_.state);
    const auto *o = outcome_name(result_.outcome);
    if (!outcome.has_state() || outcome.state != o) outcome.publish_state(o);
    if (!state.has_state() || state.state != s) state.publish_state(s);
  }

 private:
  void freeze_threshold() {
    attempt_full_ = full.value();
    attempt_tolerance_ = tolerance.value();
    high_ = threshold();
  }

  double threshold() const {
    return full.value() > tolerance.value() ?
        std::round((full.value() - tolerance.value()) * 10) / 10 : NAN;
  }

  static bool supported(const TankLevel &level) {
    return level.observed_at_ms && std::isfinite(level.available_gallons);
  }

  void accept(const TankLevel &level) {
    if (!supported(level)) return;
    const auto at = *level.observed_at_ms;
    if ((candidate_ || (active_ && engaged_)) && at >= engagement_ms_)
      levels_.observe(at, level.available_gallons);
    if (result_.state == State::Idle) {
      if (level.available_gallons >= threshold()) {
        if (!idle_high_) idle_high_ = at;
        result_.high_idle = at - *idle_high_ >= 6000;
      } else {
        idle_high_.reset();
        result_.high_idle = false;
      }
    }
  }

  void abandon() {
    active_ = engaged_ = false;
    result_ = {};
  }

  void recover_if_rising(const TankLevel &level, uint64_t at) {
    if (!candidate_) return;
    // A later report cannot prove a fill through a surge already seen.
    if (candidate_surge_ && level.observed_at_ms != at) {
      candidate_ = false;
      return;
    }
    if (!levels_.rising()) return;
    lost_fill_idle_.reset();
    candidate_ = can_recover_ = false;
    active_ = engaged_ = true;
    result_ = {State::Running, Outcome::InProgress, std::nullopt, true};
    result_.recovered_at_ms = *level.observed_at_ms;
    recovered_flush_ = {};
    if (candidate_surge_) begin_recovered_flush();
  }

  void finish() {
    if (!active_ || (!result_.sustained && !result_.recovered)) return;
    pending_stop_ = true;
    active_ = engaged_ = result_.sustained = false;
  }

  void settle(uint64_t at, bool supported_at_stop) {
    pending_stop_ = false;
    result_.endpoint_ms = at;
    result_.outcome = supported_at_stop ? levels_.endpoint(at, high_) : Outcome::Unknown;
    if (result_.outcome == Outcome::Interrupted) result_.state = State::Fault;
  }

  void on_pressure(const PressureDiagnostics &diag, PressureLoop &pressure,
                   const TankLevel &level, bool simultaneous) {
    const auto at = diag.last_sample_ms();
    const auto phase = diag.phase();
    if (diag.attempt() != attempt_) {
      attempt_ = diag.attempt();
      can_recover_ = candidate_ = engaged_ = false;
      active_ = true;
      settings_ = pressure.attempt_settings();
      freeze_threshold();
      result_ = {State::Starting, Outcome::InProgress, std::nullopt};
    }
    // A level tied with a witnessed surge can still prove renewed filling.
    // A level tied with a drop out of high pressure cannot.
    if (candidate_ && attempt_ && phase == Phase::Pause) candidate_surge_ = true;
    // A witnessed start, shutdown, flush, or idle takes precedence.
    if (phase != Phase::Unknown) {
      can_recover_ = false;
      lost_fill_idle_.reset();
    } else if (lost_fill_idle_ && diag.sample_psi() <= *lost_fill_idle_) {
      // Only the normal continuous low dwell can establish Idle now.
      pressure.allow_recovered_retry();
      lost_fill_idle_.reset();
    }
    if ((!can_recover_ && !candidate_surge_) || !radar_high_pressure(diag.sample_psi()))
      candidate_ = false;
    // Without a startup trace, accumulate the same bounded rise history
    // while waiting for the radar. A surge alone never establishes a stop.
    if (candidate_ && !attempt_)
      candidate_surge_ = rise_.observe(diag.sample_psi(), at, true, settings_);

    if (!engaged_ && (phase == Phase::Engaged || phase == Phase::Running)) {
      active_ = true;
      result_.outcome = Outcome::InProgress;
      engaged_ = true;
      engagement_ms_ = at;
      levels_.reset(at);
    }
    // Include the level exactly at engagement or shutdown, before closing
    // the interval. An idle baseline is handled after mapping the phase.
    if (simultaneous && supported(level) && (engaged_ || candidate_))
      levels_.observe(at, level.available_gallons);

    // The original detector has the whole post-gap pressure history,
    // including any rise that started before filling was corroborated.
    if (result_.recovered && (!attempt_ || phase == Phase::Unknown)) {
      observe_recovered(at, diag.sample_psi());
    } else {
      switch (phase) {
        case Phase::Starting: result_.state = State::Starting; break;
        case Phase::Engaged:
        case Phase::Running:
          result_.state = State::Running;
          result_.sustained = phase == Phase::Running;
          break;
        case Phase::Failed:
          if (!result_.endpoint_ms) {
            result_.endpoint_ms = diag.rise_ms() + pressure.recognition().onset_ms;
            result_.outcome = Outcome::Interrupted;
            active_ = engaged_ = result_.sustained = false;
          }
          result_.state = State::Fault;
          break;
        case Phase::Pause:
          finish();
          result_.state = State::WaitingForFlush;
          break;
        case Phase::Repressurizing: result_.state = State::Flushing; break;
        case Phase::Idle:
          finish();
          if (active_) abandon();
          result_.state = State::Idle;
          break;
        default:
          if (active_) abandon();
          result_.state = State::Unknown;
      }
    }
    // The surge alone may precede a flush. Wait for the terminal low
    // before enabling the normal residual-pressure dwell for a retry.
    if (result_.recovered && (pending_stop_ || result_.endpoint_ms) &&
        result_.state == State::Idle && !off_)
      pressure.allow_recovered_retry();
    off_ = result_.recovered ? result_.state == State::Idle : diag.rate_phase() == RatePhase::Off;
    if (result_.outcome == Outcome::Interrupted && result_.state != State::Unknown)
      result_.state = State::Fault;
    if (result_.state != State::Idle) {
      idle_high_.reset();
      result_.high_idle = false;
    } else if (simultaneous) {
      accept(level);
    }
  }

  void begin_recovered_flush() {
    finish();
    if (!attempt_) recovered_flush_.begin(0);
    result_.state = State::WaitingForFlush;
  }

  // A direct low return can end either kind of recovered fill. Only a
  // fill without a witnessed startup needs a separate surge detector.
  void observe_recovered(uint64_t at, float psi) {
    if (active_) {
      if (!attempt_ && rise_.observe(psi, at, true, settings_)) {
        begin_recovered_flush();
        return;
      } else if (psi <= settings_.idle) {
        finish();
        result_.state = State::Idle;
        return;
      } else {
        result_.state = State::Running;
        return;
      }
    } else if (result_.endpoint_ms) {
      recovered_flush_.observe(psi, at - *result_.endpoint_ms, settings_);
    }
    switch (recovered_flush_.state) {
      case Flush::Pause: result_.state = State::WaitingForFlush; break;
      case Flush::Repressurizing: result_.state = State::Flushing; break;
      case Flush::DirectDecay:
      case Flush::Finished: result_.state = State::Idle; break;
      default:
        if (psi <= settings_.idle) result_.state = State::Idle;
        else result_.state = State::Unknown;
    }
  }

  CycleResult result_;
  TankLevel level_;
  RefillLevels levels_;
  PressureSettings settings_;
  ShutdownRise rise_;
  PressureFlush recovered_flush_;
  std::optional<uint64_t> sample_, idle_high_;
  std::optional<float> lost_fill_idle_;
  std::optional<uint32_t> boot_;
  uint64_t engagement_ms_ = 0;
  uint32_t attempt_ = 0;
  double high_ = NAN, last_full_ = 0, last_tolerance_ = 0;
  double attempt_full_ = 0, attempt_tolerance_ = 0;
  bool active_ = false, engaged_ = false, can_recover_ = true, candidate_ = false;
  bool previous_high_ = false, candidate_surge_ = false;
  bool off_ = false, pending_stop_ = false;
};

inline RefillCycle &refill_cycle() {
  static RefillCycle cycle;
  return cycle;
}

}  // namespace water_monitor
