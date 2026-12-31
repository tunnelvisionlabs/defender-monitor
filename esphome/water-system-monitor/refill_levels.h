#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace water_monitor {

enum class RefillOutcome { Unknown, InProgress, Completed, Interrupted };

// One continuous interval on the monitor loop. Supply monotonic milliseconds
// since boot and unrounded Available Water in US gallons. Reset at engagement
// or the first eligible missed-start observation, and on any loss of support
// or change of geometry. The pressure supervisor owns the interval boundaries.
class RefillLevels {
 public:
  void reset(uint64_t start_ms) {
    start_ms_ = start_ms;
    count_ = next_ = 0;
  }

  // Feed actual filtered observations only. A repeated level at a new
  // observation time can corroborate full. A cached timestamp cannot.
  void observe(uint64_t at_ms, double gallons) {
    if (at_ms < start_ms_ || (count_ && at_ms < prior(0).at_ms)) return;
    if (!std::isfinite(gallons) || gallons < 0) {
      reset(at_ms);
      return;
    }
    while (count_ && at_ms - prior(count_ - 1).at_ms > kHistoryMs) --count_;
    if (count_ && (at_ms - start_ms_) / 1000 == (prior(0).at_ms - start_ms_) / 1000) {
      samples_[(next_ + samples_.size() - 1) % samples_.size()] = {at_ms, gallons};
      return;
    }
    samples_[next_] = {at_ms, gallons};
    next_ = (next_ + 1) % samples_.size();
    if (count_ < samples_.size()) ++count_;
  }

  // Check only when a fresh eligible level arrives. Use the entire trailing
  // interval, so a late trough cannot replace the true starting level.
  bool rising() const {
    if (count_ < 3) return false;
    const auto &last = prior(0);
    size_t oldest = count_ - 1;
    while (last.at_ms - prior(oldest).at_ms > 45000) --oldest;
    const auto &first = prior(oldest);
    if (last.at_ms - first.at_ms < 20000 || last.gallons < first.gallons + 0.30) return false;
    const double margin = std::max(0.08, 0.10 * (last.gallons - first.gallons));
    for (size_t i = 1; i < oldest; ++i) {
      const auto &p = prior(i);
      if (p.at_ms - first.at_ms >= kSeparationMs && last.at_ms - p.at_ms >= kSeparationMs &&
          p.gallons >= first.gallons + margin && p.gallons <= last.gallons - margin) return true;
    }
    return false;
  }

  // Call once at the supported stop, before any flush withdrawals. The
  // caller freezes the result. Pass full minus tolerance, or NaN if unset.
  RefillOutcome endpoint(uint64_t now_ms, double high_gallons) const {
    if (!count_ || !std::isfinite(high_gallons) || high_gallons <= 0) return RefillOutcome::Unknown;
    const auto &last = prior(0);
    if (now_ms < last.at_ms || now_ms - last.at_ms > kSeparationMs) return RefillOutcome::Unknown;
    const Sample *latest_high = nullptr;
    bool stopped_short = false;
    for (size_t i = 0; i < count_; ++i) {
      const auto &p = prior(i);
      if (now_ms - p.at_ms > kHistoryMs) break;
      if (p.gallons >= high_gallons) {
        if (!latest_high) latest_high = &p;
        else if (latest_high->at_ms - p.at_ms >= kSeparationMs) return RefillOutcome::Completed;
      } else if (last.gallons < high_gallons && last.at_ms - p.at_ms >= kSeparationMs) {
        // Keep looking. An earlier corroborated high takes precedence.
        stopped_short = true;
      }
    }
    return stopped_short ? RefillOutcome::Interrupted : RefillOutcome::Unknown;
  }

 private:
  static constexpr uint64_t kHistoryMs = 90000, kSeparationMs = 6000;
  struct Sample { uint64_t at_ms; double gallons; };
  // Both ends of the 90 s interval can occupy distinct elapsed seconds.
  std::array<Sample, kHistoryMs / 1000 + 1> samples_{};
  uint64_t start_ms_ = 0;
  size_t count_ = 0, next_ = 0;

  const Sample &prior(size_t back) const {
    return samples_[(next_ + samples_.size() - 1 - back) % samples_.size()];
  }
};

}  // namespace water_monitor
