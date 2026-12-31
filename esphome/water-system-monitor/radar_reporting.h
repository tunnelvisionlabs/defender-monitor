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

// Count real conversions in (now - 3 s, now], including invalid frames.
// The cap covers twice the usual 10 Hz stream. At higher rates keep the
// newest 64. The same fraction works for a 1 Hz Modbus source.
class RadarCoverage {
 public:
  void clear() { size_ = 0; }

  void add(uint32_t at, bool valid) {
    samples_[head_] = {at, valid};
    head_ = (head_ + 1) % samples_.size();
    if (size_ < samples_.size()) ++size_;
  }

  bool supported(uint32_t now) const {
    size_t total = 0, valid = 0;
    uint32_t latest = 0;
    bool distinct = false;
    while (total < size_) {
      const auto &p = samples_[(head_ + samples_.size() - 1 - total) % samples_.size()];
      if (now - p.at >= 3000) break;
      ++total;
      if (!p.valid) continue;
      if (!valid) latest = p.at;
      else if (p.at != latest) distinct = true;
      ++valid;
    }
    // A burst in one UART drain cannot by itself establish recovery.
    return distinct && valid * 3 >= total * 2 && now - latest <= 1000;
  }

 private:
  struct Sample { uint32_t at; bool valid; };
  std::array<Sample, 64> samples_{};
  size_t head_ = 0, size_ = 0;
};

// One per LD8001H, called synchronously on the ESPHome loop. Reports are
// radar distances in metres. All direction decisions refer to water level.
class RadarReportGate {
 public:
  // Call once per decoded filtered frame (metres or NaN) before the 1 Hz
  // decision. Use measured monotonic ms and the reader's stale-gap flag.
  void sample(float metres, uint32_t now, bool after_gap) {
    if (after_gap || (have_frame_ && now - last_frame_at_ >= 3000)) {
      coverage_.clear();
      restart_ = true;
      fresh_ = false;
      averaging_ = false;
      count_ = 0;
    }
    have_frame_ = received_ = true;
    last_frame_at_ = now;
    latest_valid_ = std::isfinite(metres);
    coverage_.add(now, latest_valid_);
    if (!latest_valid_) {
      // A missing reading breaks continuous small-refill evidence but
      // contributes no weight to a supported pressurized window.
      count_ = 0;
      return;
    }
    // Both protocols resolve millimetres. Comparing in that unit avoids a
    // 10 mm change appearing just below threshold due to float subtraction.
    const auto mm = static_cast<uint16_t>(std::lround(metres * 1000.0f));
    latest_mm_ = mm;
    fresh_ = true;
    if (averaging_) {
      // Count each decoded frame once, even if several arrive together or
      // the distance repeats. The idle history capacity does not limit this.
      fill_sum_mm_ += mm;
      if (!fill_count_ || mm < fill_min_mm_) fill_min_mm_ = mm;
      if (!fill_count_ || mm > fill_max_mm_) fill_max_mm_ = mm;
      ++fill_count_;
    } else {
      observe_idle(mm, now);
    }
  }

  // Call at each reader check with local psi (NaN if unknown) and monotonic
  // ms. Return metres, NaN on loss, or nothing to hold the previous report.
  // Silence retains the last report until the reader's 3 s stale deadline.
  std::optional<float> report(float psi, uint32_t now) {
    starts_series_ = false;
    const bool fresh = fresh_, received = received_, restart = restart_;
    fresh_ = received_ = restart_ = false;
    const bool stale = !have_frame_ || now - last_frame_at_ >= 3000;
    const bool available = std::isfinite(reported_distance_mm_);
    if (stale || (received ? !coverage_.supported(now) : !available)) {
      averaging_ = false;
      count_ = 0;
      // Rebuild confidence from new samples. A post-gap frame already
      // belongs to the new history, even if it arrived before this check.
      if (stale || (available && !restart)) coverage_.clear();
      if (stale) have_frame_ = false;
      if (reported_ && !available) return std::nullopt;
      return publish(NAN, now);
    }
    const float mm = latest_mm_;
    // Inlet pressure alone cannot distinguish production from a flush.
    const bool filling = radar_high_pressure(psi);
    if (filling != averaging_) {
      // A mode change discards the unfinished window. Do not let a ripple
      // during filling count toward the one-minute idle persistence check.
      averaging_ = filling;
      count_ = 0;
      if (filling) {
        previous_fill_mm_ = NAN;
        start_fill_window(now);
      } else if (fresh && latest_valid_) {
        observe_idle(latest_mm_, last_frame_at_);
      }
    }
    // The reader can repeat a cached observation before its 3 s timeout.
    // Never turn a pressure change alone into a fresh distance measurement.
    if (fresh && (!available || restart)) {
      starts_series_ = true;
      return publish(mm, now);
    }
    if (averaging_) {
      if (now - fill_start_ < kFillMs) return std::nullopt;
      const double current = fresh && fill_count_ ? fill_mean_mm() : NAN;
      start_fill_window(now);
      // Only overlap consecutive supported windows. Reusing the blended
      // report here would give old frames an unbounded influence.
      const double previous = previous_fill_mm_;
      previous_fill_mm_ = current;
      if (!std::isfinite(current)) return std::nullopt;
      return publish(std::isfinite(previous) ? (2 * current + previous) / 3 : current, now);
    }
    if (!fresh) return std::nullopt;
    const double level_change = level_change_mm(mm);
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
      if (n) return publish(static_cast<double>(sum) / n, now);
    }
    return std::nullopt;
  }

  // Read with a new report, before ESPHome rounds the public value to
  // float metres. Includes fractional averages and NaN on loss.
  double reported_mm() const { return reported_distance_mm_; }

  // Read synchronously with the report. A stale gap may end before a check
  // can publish loss, even when the supported distance returns unchanged.
  bool starts_series() const { return starts_series_; }

 private:
  double fill_mean_mm() const {
    // Remove one sample from each tail, at most 10% per side. Sparse
    // windows (including 1 Hz Modbus) keep every conversion.
    if (fill_count_ < 10) return static_cast<double>(fill_sum_mm_) / fill_count_;
    const auto sum = fill_sum_mm_ - fill_min_mm_ - fill_max_mm_;
    return static_cast<double>(sum) / (fill_count_ - 2);
  }

  void start_fill_window(uint32_t now) {
    fill_start_ = now;
    fill_sum_mm_ = 0;
    fill_count_ = 0;
  }

  void observe_idle(uint16_t mm, uint32_t now) {
    const double rise = level_change_mm(mm);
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
  double level_change_mm(double distance_mm) const {
    return reported_distance_mm_ - distance_mm;
  }

  std::optional<float> publish(double mm, uint32_t now) {
    reported_ = true;
    reported_at_ = now;
    reported_distance_mm_ = mm;
    count_ = 0;
    return static_cast<float>(mm / 1000.0);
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
  uint16_t fill_min_mm_ = 0, fill_max_mm_ = 0;
  double previous_fill_mm_ = NAN;
  RadarCoverage coverage_;
  uint16_t latest_mm_ = 0;
  bool received_ = false, have_frame_ = false, restart_ = false, latest_valid_ = false;
  double reported_distance_mm_ = NAN;
  bool reported_ = false, fresh_ = false, averaging_ = false;
  bool starts_series_ = false;
};

inline RadarReportGate &radar_report_gate() {
  static RadarReportGate gate;
  return gate;
}

}  // namespace water_monitor
