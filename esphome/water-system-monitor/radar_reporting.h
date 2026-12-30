#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace water_monitor {

inline bool radar_high_pressure(float psi) {
  return std::isfinite(psi) && psi > 20.0f;
}

// Count decoded frames, including repeated distances. No cached observations
// or HA reporting decisions enter this measurement. Used on the UART loop.
class RadarFrameRate {
 public:
  struct Window {
    uint32_t frames = 0, valid = 0, duration_ms = 0, ended_at = 0;
    float hz() const { return duration_ms ? frames * 1000.0f / duration_ms : NAN; }
  };

  // Tick before draining the UART, even when disconnected. A completed
  // window with zero frames is distinct from the initial warmup interval.
  void tick(uint32_t now) {
    if (!started_) {
      started_ = true;
      start_ = now;
    } else if (now - start_ >= 10000) {
      last_ = {frames_, valid_, now - start_, now};
      frames_ = valid_ = 0;
      start_ = now;
    }
  }

  void frame(float filtered_metres) {
    ++frames_;
    if (std::isfinite(filtered_metres)) ++valid_;
  }

  const Window &last() const { return last_; }

 private:
  bool started_ = false;
  uint32_t start_ = 0, frames_ = 0, valid_ = 0;
  Window last_;
};

inline RadarFrameRate &radar_frame_rate() {
  static RadarFrameRate rate;
  return rate;
}

// One per LD8001H, called synchronously on the ESPHome loop. Reports are
// radar distances in metres. All direction decisions refer to water level.
class RadarReportGate {
 public:
  // Called for each received filtered frame, before the 1 Hz decision.
  // Invalid frames and stale gaps interrupt a sustained refill, even when
  // fresh data arrives before the next check. Never average across a gap.
  void sample(float metres, uint32_t now, bool after_gap) {
    fresh_ = true;
    if (after_gap) {
      averaging_ = false;
      count_ = 0;
    }
    if (!std::isfinite(metres)) {
      // An isolated invalid frame contributes no weight. If the latest
      // reading is still invalid at the check, report() ends the window.
      count_ = 0;
      return;
    }
    // Both protocols resolve millimetres. Comparing in that unit avoids a
    // 10 mm change appearing just below threshold due to float subtraction.
    const auto mm = static_cast<uint16_t>(std::lround(metres * 1000.0f));
    if (averaging_) {
      // Count each decoded frame once, even if several arrive together or
      // the distance repeats. The idle history capacity does not limit this.
      fill_sum_mm_ += mm;
      ++fill_count_;
      last_frame_at_ = now;
    } else {
      observe_idle(mm, now);
    }
  }

  // Call once per reader observation, passing the latest filtered distance
  // in metres, local pressure in psi, and monotonic time in ms. Empty means
  // suppress. A returned NaN publishes loss of valid radar data immediately.
  std::optional<float> report(float metres, float psi, uint32_t now) {
    const bool fresh = fresh_;
    fresh_ = false;
    if (!std::isfinite(metres)) {
      averaging_ = false;
      count_ = 0;
      if (reported_ && !std::isfinite(reported_distance_mm_)) return std::nullopt;
      return publish(NAN, now);
    }
    const float mm = std::round(metres * 1000.0f);
    // Inlet pressure alone cannot distinguish production from a flush.
    const bool filling = radar_high_pressure(psi);
    if (filling != averaging_) {
      // A mode change discards the unfinished window. Do not let a ripple
      // during filling count toward the one-minute idle persistence check.
      averaging_ = filling;
      count_ = 0;
      if (filling) {
        start_fill_window(now);
      } else if (fresh) {
        observe_idle(static_cast<uint16_t>(mm), last_frame_at_);
      }
    }
    // The reader can repeat a cached observation before its 3 s timeout.
    // Never turn a pressure change alone into a fresh distance measurement.
    if (fresh && !std::isfinite(reported_distance_mm_)) return publish(mm, now);
    if (averaging_) {
      if (now - fill_start_ < kFillMs) return std::nullopt;
      const auto samples = fill_count_;
      const auto sum = fill_sum_mm_;
      start_fill_window(now);
      if (!fresh || !samples) return std::nullopt;
      return publish(static_cast<float>(sum) / samples, now);
    }
    if (!fresh) return std::nullopt;
    const float level_change = level_change_mm(mm);
    // Report every drawdown. Hold only a small apparent refill while the
    // inlet is at low or unknown pressure, relative to the reported level.
    if (level_change < 0 || level_change >= kImmediateRefillMm) {
      return publish(mm, now);
    }
    if (level_change == 0 && now - reported_at_ >= kRefreshMs) return publish(mm, now);
    if (count_ && now - held_since_ >= kRefreshMs) {
      // Only actual frames in (now - 5 s, now] receive weight. The last
      // published mean, including fractional mm, becomes the next reference.
      uint32_t sum = 0;
      size_t n = 0;
      for (; n < count_; ++n) {
        const auto &p = window_[(next_ + window_.size() - 1 - n) % window_.size()];
        if (now - p.at >= 5000) break;
        sum += p.mm;
      }
      if (n) return publish(static_cast<float>(sum) / n, now);
    }
    return std::nullopt;
  }

 private:
  void start_fill_window(uint32_t now) {
    fill_start_ = now;
    fill_sum_mm_ = 0;
    fill_count_ = 0;
  }

  void observe_idle(uint16_t mm, uint32_t now) {
    const float rise = level_change_mm(mm);
    if (!(rise > 0 && rise < kImmediateRefillMm)) {
      count_ = 0;
      return;
    }
    if (!count_) held_since_ = now;
    window_[next_] = {now, mm};
    next_ = (next_ + 1) % window_.size();
    if (count_ < window_.size()) ++count_;
  }

  // The radar looks down. A longer air gap means less water in the tank.
  float level_change_mm(float distance_mm) const {
    return reported_distance_mm_ - distance_mm;
  }

  std::optional<float> publish(float mm, uint32_t now) {
    reported_ = true;
    reported_at_ = now;
    reported_distance_mm_ = mm;
    count_ = 0;
    return mm / 1000.0f;
  }

  static constexpr float kImmediateRefillMm = 10.0f;
  static constexpr uint32_t kFillMs = 3000;
  static constexpr uint32_t kRefreshMs = 60000;
  struct Frame { uint32_t at; uint16_t mm; };
  std::array<Frame, 64> window_{};  // 50 frames at 10 Hz, plus timing margin.
  size_t next_ = 0, count_ = 0;
  uint32_t held_since_ = 0, reported_at_ = 0;
  uint32_t fill_start_ = 0, fill_count_ = 0, last_frame_at_ = 0;
  uint64_t fill_sum_mm_ = 0;
  float reported_distance_mm_ = NAN;
  bool reported_ = false, fresh_ = false, averaging_ = false;
};

}  // namespace water_monitor
