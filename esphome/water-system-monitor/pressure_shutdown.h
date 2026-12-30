#pragma once

#include <cmath>

#include "pressure_settings.h"
#include "pressure_trace.h"

namespace water_monitor {

// Feed each attempted conversion (psi or NaN, monotonic ms) on the sampler
// loop. Only continuous running samples provide a baseline. The caller owns
// the decision to latch a stop and whether to open a trace.
class ShutdownRise {
 public:
  bool observe(float psi, uint32_t now, bool running, const PressureSettings &settings) {
    if (size_ && now - prior(1).ms > kHistoryMs) size_ = 0;
    const bool trigger = running && std::isfinite(psi) && psi >= settings.shutdown_threshold &&
                         rose(psi, now, settings.shutdown_rise);
    history_[head_] = {now, psi};
    head_ = (head_ + 1) % history_.size();
    if (size_ < history_.size()) ++size_;
    if (!running) running_samples_ = 0;
    else if (running_samples_ < kPriorSamples) ++running_samples_;
    return trigger;
  }

  // Copy the lead-in immediately after a trigger. Offsets exclude the
  // triggering conversion itself. Keep gaps and invalid readings visible.
  template<typename Append>
  void lead_in(Append append) const {
    for (size_t i = size_; i > 1; --i) {
      const auto &p = prior(i);
      const uint32_t age = prior(1).ms - p.ms;
      if (age <= kHistoryMs) append(-static_cast<int32_t>(age), p.psi);
    }
  }

  static constexpr uint32_t kHistoryMs = 2000, kGapMs = 150;

 private:
  struct Sample { uint32_t ms; float psi; };

  const Sample &prior(size_t back) const {
    return history_[(head_ + history_.size() - back) % history_.size()];
  }

  // One second spans twenty target polls. Look back only through contiguous
  // running samples so startup recovery or a reconnect cannot supply the rise.
  bool rose(float psi, uint32_t now, float rise) const {
    uint32_t next = now;
    for (size_t i = 1; i <= size_ && i <= running_samples_; ++i) {
      const auto &p = prior(i);
      const uint32_t age = now - p.ms;
      if (age > 1000 || next - p.ms > kGapMs || !std::isfinite(p.psi)) break;
      if (age && psi - p.psi >= rise) return true;
      next = p.ms;
    }
    return false;
  }

  // The trigger occupies its own slot so the capture can still read all
  // 48 preceding samples without a second history buffer.
  static constexpr size_t kPriorSamples = 48;
  std::array<Sample, kPriorSamples + 1> history_{};
  size_t head_ = 0, size_ = 0, running_samples_ = 0;
};

// Independent of startup buffer rotation. The latest suspected stop stays
// readable across retries until the next qualifying stop or reboot.
class PressureShutdown {
 public:
  using Trace = PressureTrace<480>;  // 441 nominal points plus scheduler margin.

  // Feed every attempted conversion on the sampler loop, including NaN.
  // Supply the running attempt's number, or zero before sustained operation.
  // Return true once at the first qualifying sample, even during another burst.
  bool record(float psi, uint32_t now, uint32_t running, const PressureSettings &settings) {
    const bool trigger = rise_.observe(psi, now, running && running != trace_.number, settings);
    if (trigger) {
      start_ = now;
      trace_.number = running;
      trace_.count = 0;
      trace_.complete = false;
      active_ = true;
      covered_ = true;
      rise_.lead_in([this](int32_t offset, float value) { append(offset, value); });
    }
    if (active_) {
      const uint32_t ms = elapsed_ms(now);
      // A very long interruption cannot be represented as a signed offset.
      if (ms <= INT32_MAX) append(static_cast<int32_t>(ms), psi);
      if (ms >= kAfterMs) {
        active_ = false;
        trace_.complete = covered_ && ms <= kAfterMs + kGapMs && trace_.count >= 397;
      }
    }
    return trigger;
  }

  bool active() const { return active_; }
  uint32_t elapsed_ms(uint32_t now) const { return now - start_; }
  const Trace &trace() const { return trace_; }

 private:
  static constexpr uint32_t kHistoryMs = ShutdownRise::kHistoryMs, kAfterMs = 20000,
                            kGapMs = ShutdownRise::kGapMs;

  void append(int32_t offset, float psi) {
    if (trace_.count == trace_.points.size()) {
      covered_ = false;
      return;
    }
    const int32_t previous = trace_.count ? trace_.points[trace_.count - 1].offset_ms :
                                           -static_cast<int32_t>(kHistoryMs);
    if (!std::isfinite(psi) || static_cast<uint32_t>(offset - previous) > kGapMs) covered_ = false;
    trace_.points[trace_.count++] = {offset, psi};
  }

  Trace trace_;
  ShutdownRise rise_;
  uint32_t start_ = 0;
  bool active_ = false, covered_ = false;
};

}  // namespace water_monitor
