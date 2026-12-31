#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "pressure_trace.h"

namespace water_monitor {

// All times are relative to the first observed rise, not to motor engagement.
// A permeate flush can produce the same pressure trace. No control outputs.
class PressureStartup {
 public:
  enum class Event { None, Started, Finished };
  using Point = PressurePoint;
  // 40 prior and 300 burst samples nominally, with margin for scheduler jitter.
  using Trace = PressureTrace<368>;
  struct Summary {
    uint32_t valid = 0;
    uint32_t invalid = 0;
    uint32_t max_gap_ms = 0;
    bool complete = false;
    float before = NAN;       // Mean [-2, 0) s
    float peak = NAN;         // Maximum [0, 15) s
    float reference = NAN;    // Mean [3, 5) s
    float minimum = NAN;      // Minimum [5, 15) s
    float minimum_s = NAN;    // First occurrence of that minimum
    float drop = NAN;         // Signed reference minus minimum
    float late = NAN;         // Mean [13, 15) s
  };

  // Call once per attempted conversion in the ESPHome main loop. Use actual
  // monotonic ms, including for missing data. All intervals tolerate wrap.
  // During a shutdown pause, keep the fixed low dwell rules but consume
  // a qualifying rebound without opening a second startup trace.
  Event record(float psi, uint32_t now, bool in_pause = false) {
    if (active_) {
      const uint32_t elapsed = now - start_;
      if (elapsed < kDurationMs) {
        append(static_cast<int32_t>(elapsed), psi);
        return Event::None;
      }
      active_ = false;
      summarize();
      traces_[current_].complete = summary_.complete;
      observe_idle(psi, now);
      return Event::Finished;
    }
    if (have_previous_ && now - previous_ > kMaxGapMs) reset_idle();
    const bool normal = idle_.armed && psi >= kRisePsi;
    const bool retry = retry_enabled_ && residual_.armed && psi >= kRetryRisePsi;
    if (std::isfinite(psi) && (normal || retry)) {
      if (in_pause) {
        reset_idle();
        return Event::None;
      }
      active_ = true;
      retry_enabled_ = false;
      // Keep the preceding attempt readable while recording its retry.
      const uint32_t next = number() + 1;
      current_ ^= 1;
      auto &trace = traces_[current_];
      trace.number = next;
      trace.count = 0;
      trace.complete = false;
      start_ = now;
      overflow_ = false;
      for (size_t i = 0; i < history_size_; ++i) {
        const auto &item = history_[(head_ + history_.size() - history_size_ + i) % history_.size()];
        const uint32_t age = now - item.ms;
        if (age <= kIdleMs) append(-static_cast<int32_t>(age), item.psi);
      }
      reset_idle();
      append(0, psi);
      return Event::Started;
    }
    observe_idle(psi, now);
    return Event::None;
  }

  // After record(), count the witnessed low return of a corroborated
  // fill as the first possible residual dwell sample. A missed start
  // has no trace to summarize, and this creates no capture or attempt.
  void allow_recovered_retry(float psi, uint32_t now) {
    if (active_ || retry_enabled_ || !have_previous_ || previous_ != now) return;
    retry_enabled_ = true;
    residual_.observe(psi <= kRetryLowPsi, now);
  }

  bool active() const { return active_; }
  // A fresh low dwell has armed at least one start rule since boot or
  // the end of the last capture. Invalid input clears both rules.
  bool armed() const { return idle_.armed || residual_.armed; }
  uint32_t number() const { return trace().number; }  // Since boot, including in progress.
  uint32_t elapsed_ms(uint32_t now) const { return now - start_; }
  // Summary changes on Finished. The two buffers rotate on Started. Read only
  // points [0, count) synchronously on this loop. Number zero means no trace.
  const Summary &summary() const { return summary_; }
  const Trace &trace() const { return traces_[current_]; }
  const Trace &previous_trace() const { return traces_[current_ ^ 1]; }
  size_t size() const { return trace().count; }
  const Point &point(size_t i) const { return trace().points[i]; }

 private:
  // Trigger defaults only. Require observed idle after boot or lost data so
  // a reboot or sensor reconnection under pressure cannot count as a start.
  // Allow residual pressure from the permeate flush valve without changing
  // the measured pressure or lowering the threshold for a new rise.
  static constexpr float kIdlePsi = 3.0f;
  static constexpr float kRisePsi = 5.0f;
  // A retry can start with about 7 psi left in the line. Progressive backoff
  // makes elapsed time a poor trigger. Require a new low dwell and recovery.
  static constexpr float kRetryLowPsi = 15.0f;
  static constexpr float kRetryRisePsi = 20.0f;
  static constexpr uint32_t kIdleMs = 2000;
  static constexpr uint32_t kDurationMs = 15000;
  static constexpr uint32_t kMaxGapMs = 150;
  static constexpr uint32_t kMinValid = 270;  // 90% of nominal 20 Hz
  struct Prior { uint32_t ms; float psi; };
  struct LowDwell {
    uint32_t since = 0;
    bool timing = false, armed = false;

    void observe(bool low, uint32_t now) {
      if (armed) return;
      if (low && !timing) since = now;
      timing = low;
      armed = low && now - since >= kIdleMs;
    }
  };
  struct Mean {
    float sum = 0;
    unsigned count = 0;
    void add(float psi) { sum += psi; ++count; }
    float value() const { return count ? sum / count : NAN; }
  };

  void reset_idle() {
    have_previous_ = false;
    idle_ = {};
    residual_ = {};
    history_size_ = 0;
  }

  void observe_idle(float psi, uint32_t now) {
    if (!std::isfinite(psi)) {
      reset_idle();
      return;
    }
    idle_.observe(psi <= kIdlePsi, now);
    if (retry_enabled_) residual_.observe(psi <= kRetryLowPsi, now);
    previous_ = now;
    have_previous_ = true;
    history_[head_] = {now, psi};
    head_ = (head_ + 1) % history_.size();
    if (history_size_ < history_.size()) ++history_size_;
  }

  void append(int32_t offset, float psi) {
    auto &trace = traces_[current_];
    if (trace.count == trace.points.size()) {
      overflow_ = true;
      return;
    }
    trace.points[trace.count++] = {offset, psi};
  }

  void summarize() {
    Summary result;
    Mean before, reference, late;
    float peak = -INFINITY, minimum = INFINITY;
    uint32_t minimum_ms = 0, previous = 0;
    for (size_t i = 0; i < size(); ++i) {
      const Point &p = point(i);
      if (p.offset_ms < 0) {
        before.add(p.psi);
        continue;
      }
      if (!std::isfinite(p.psi)) {
        ++result.invalid;
        continue;
      }
      ++result.valid;
      const auto ms = static_cast<uint32_t>(p.offset_ms);
      if (ms - previous > result.max_gap_ms) result.max_gap_ms = ms - previous;
      previous = ms;
      if (p.psi > peak) peak = p.psi;
      if (ms >= 3000 && ms < 5000) reference.add(p.psi);
      if (ms >= 5000 && p.psi < minimum) {
        minimum = p.psi;
        minimum_ms = ms;
      }
      if (ms >= 13000) late.add(p.psi);
    }
    // An observed high is enough to watch for a retry even if a different
    // sample was missing. Only a fresh low dwell can arm it after this point.
    retry_enabled_ = peak >= kRetryRisePsi;
    // Include a missing tail even if no valid conversion followed the gap.
    if (kDurationMs - previous > result.max_gap_ms) result.max_gap_ms = kDurationMs - previous;
    result.complete = !overflow_ && !result.invalid && result.valid >= kMinValid &&
                      result.max_gap_ms <= kMaxGapMs && before.count && reference.count &&
                      late.count && std::isfinite(minimum);
    if (result.complete) {
      result.before = before.value();
      result.peak = peak;
      result.reference = reference.value();
      result.minimum = minimum;
      result.minimum_s = minimum_ms / 1000.0f;
      result.drop = result.reference - minimum;
      result.late = late.value();
    }
    summary_ = result;
  }

  std::array<Prior, 48> history_{};
  std::array<Trace, 2> traces_{};
  size_t head_ = 0, history_size_ = 0, current_ = 0;
  uint32_t previous_ = 0, start_ = 0;
  LowDwell idle_, residual_;
  bool have_previous_ = false, retry_enabled_ = false;
  bool active_ = false, overflow_ = false;
  Summary summary_;
};

}  // namespace water_monitor
