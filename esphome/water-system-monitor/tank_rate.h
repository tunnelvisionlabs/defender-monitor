#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

#include "rate_phase.h"
#include "tank_volume.h"

namespace water_monitor {

enum class RateMethod { None, Recent, Steady, Extended, QuietIdle };
enum class RateEvidence {
  CurrentPhase, CrossesTransition, PhaseUnknown, QuietIdle, Collecting, SourceUnavailable
};

struct RateResult {
  double gpm = NAN, span_s = NAN, age_s = NAN;
  RateMethod method = RateMethod::None;
  RateEvidence evidence = RateEvidence::SourceUnavailable;

  bool measured() const { return std::isfinite(span_s); }
};

struct RatePoint {
  uint64_t at_ms;
  double gallons;
};

// One instance per tank, called synchronously on the monitor loop. Supply
// a coherent local snapshot at each event and at least once per second.
// Apply pressure and validity at the observation time before the new level.
// Positive US gal/min means tank loss. Quiet eligibility must be proven by
// idle supervision, never inferred just from a missing or expired rate.
class TankRate {
 public:
  RateResult update(uint64_t now, RatePhase phase, uint32_t attempt, bool quiet_eligible,
                    const TankLevel &level) {
    const bool gap = initialized_ && (now < evaluated_ || now - evaluated_ > 150000);
    const bool reset = !initialized_ || gap || level.revision != revision_ || level.series != series_;
    const bool boundary = !initialized_ || gap || attempt != attempt_ ||
        (phase != phase_ && !(phase_ == RatePhase::Engaged && phase == RatePhase::Running));
    initialized_ = true;
    evaluated_ = now;
    revision_ = level.revision;
    series_ = level.series;
    phase_ = phase;
    attempt_ = attempt;
    if (boundary) phase_since_ = now;

    const bool valid = std::isfinite(level.available_gallons) && level.available_gallons >= 0 &&
                       level.observed_at_ms && *level.observed_at_ms <= now;
    if (reset || !valid) {
      clear();
      last_observation_.reset();
      last_volume_ = NAN;
    }
    if (!valid) return {};

    expire(now);
    if (boundary && (phase == RatePhase::Off || phase == RatePhase::Failed ||
                     phase == RatePhase::Shutdown)) {
      // A stopped fill cannot later reappear as an extended fit. A measured
      // draw, on the other hand, can remain useful across a pressure change.
      if (fit_.gpm < 0 || (!measured() && count_ > 1 && points_[0].gallons < last().gallons))
        clear();
    }

    const auto at = *level.observed_at_ms;
    // A geometry edit reuses the old distance for display only. Wait for
    // the next actual report before starting a timing interval.
    if (at == now && (!last_observation_ || at > *last_observation_)) {
      last_observation_ = at;
      const double volume = level.available_gallons;
      if (volume != last_volume_) {
        const bool falling = volume < last_volume_;
        last_volume_ = volume;
        changed_ = at;
        retired_draw_ = false;
        if (count_ && at - last().at_ms > 360000) clear();
        append({at, volume});
        if (count_ >= 3 && (phase != RatePhase::Off || falling)) fit();
      }
    }
    if (measured()) {
      const auto evidence = phase == RatePhase::Unknown ? RateEvidence::PhaseUnknown :
          fit_.start < phase_since_ ? RateEvidence::CrossesTransition : RateEvidence::CurrentPhase;
      return {fit_.gpm, seconds(fit_.end - fit_.start), seconds(now - fit_.end), fit_.method, evidence};
    }
    if (quiet_eligible && phase == RatePhase::Off && std::isfinite(last_volume_) &&
        now - changed_ > (retired_draw_ && !count_ ? 30000u : 120000u))
      return {0, NAN, NAN, RateMethod::QuietIdle, RateEvidence::QuietIdle};
    return {NAN, NAN, NAN, RateMethod::None, RateEvidence::Collecting};
  }

  // Chronological points retained for this series. Borrow until the next
  // update. Clock ticks can expire evidence but cannot create a point.
  const RatePoint *points() const { return points_.data(); }
  size_t size() const { return count_; }
  uint64_t phase_since_ms() const { return phase_since_; }
  uint64_t endpoint_ms() const { return fit_.end; }

 private:
  struct Fit {
    double gpm = NAN, lifetime_s = 0;
    uint64_t start = 0, end = 0;
    RateMethod method = RateMethod::None;
  };

  static double seconds(uint64_t ms) { return ms / 1000.0; }
  static double round6(double v) { return std::round(v * 1e6) / 1e6; }
  static double round4(double v) { return std::round(v * 1e4) / 1e4; }
  bool measured() const { return fit_.method != RateMethod::None; }
  const RatePoint &last() const { return points_[count_ - 1]; }

  void clear() {
    count_ = 0;
    fit_ = {};
    retired_draw_ = false;
  }

  void discard(size_t n) {
    if (!n) return;
    std::move(points_.begin() + n, points_.begin() + count_, points_.begin());
    count_ -= n;
  }

  void expire(uint64_t now) {
    size_t drop = 0;
    if (measured() && seconds(now - fit_.end) > fit_.lifetime_s) {
      if (fit_.method != RateMethod::Extended) {
        while (drop < count_ && points_[drop].at_ms <= fit_.end) ++drop;
        retired_draw_ = fit_.gpm > 0;
      }
      fit_ = {};
    }
    while (drop < count_ && (now - points_[drop].at_ms > 900000 ||
           (drop + 3 < count_ && now - points_[drop + 3].at_ms > 300000))) ++drop;
    discard(drop);
  }

  void append(RatePoint point) {
    if (count_ > 1) {
      const uint64_t before = points_[count_ - 2].at_ms;
      if (last().at_ms - before < 5000 && !(before < phase_since_ && last().at_ms >= phase_since_))
        --count_;
    }
    if (count_ == points_.size()) discard(1);
    points_[count_++] = point;
  }

  // All selected windows are suffixes of the same chronological buffer.
  size_t within(size_t begin, uint64_t ms) const {
    while (last().at_ms - points_[begin].at_ms > ms) ++begin;
    return begin;
  }

  size_t recent_start(size_t eligible) const {
    size_t first = within(eligible, 45000);
    if (count_ - first < 4)
      first = std::max(within(eligible, 90000), count_ > 4 ? count_ - 4 : 0);
    if (phase_ != RatePhase::Off && measured() && fit_.gpm != 0) {
      size_t extreme = first;
      for (size_t i = first + 1; i < count_; ++i) {
        const double change = round6(points_[i].gallons - points_[extreme].gallons);
        if ((fit_.gpm > 0 && change < 0) || (fit_.gpm < 0 && change > 0)) extreme = i;
      }
      if (last().at_ms - points_[extreme].at_ms >= 20000 &&
          std::fabs(round6(last().gallons - points_[extreme].gallons)) >= 0.30)
        first = extreme;
    }
    return first;
  }

  // Sort pair indices rather than allocating up to 2,016 doubles on the
  // ESP32 loop stack. Keep the workspace in the estimator, bounded even
  // when rapid phase changes prevent normal five-second thinning.
  double median(size_t first) {
    size_t n = 0;
    for (size_t i = first; i + 1 < count_; ++i)
      for (size_t j = i + 1; j < count_; ++j)
        if (points_[j].at_ms - points_[i].at_ms >= 5000)
          pairs_[n++] = static_cast<uint16_t>(i * kCapacity + j);
    const auto slope = [&](uint16_t pair) {
      const auto &a = points_[pair / kCapacity], &b = points_[pair % kCapacity];
      return (a.gallons - b.gallons) * 60000 / (b.at_ms - a.at_ms);
    };
    const auto less = [&](uint16_t a, uint16_t b) { return slope(a) < slope(b); };
    auto mid = pairs_.begin() + n / 2;
    std::nth_element(pairs_.begin(), mid, pairs_.begin() + n, less);
    if (n % 2) return slope(*mid);
    return (slope(*mid) + slope(*std::max_element(pairs_.begin(), mid, less))) / 2;
  }

  double recent(size_t first) {
    const auto &start = points_[first];
    if (count_ - first < 3 || last().at_ms - start.at_ms < 20000) return NAN;
    const double delta = round6(start.gallons - last().gallons);
    if (std::fabs(delta) < 0.30 || (phase_ == RatePhase::Off && delta < 0)) return NAN;
    const double margin = std::max(0.08, round6(0.10 * std::fabs(delta)));
    const double low = std::min(start.gallons, last().gallons);
    const double high = std::max(start.gallons, last().gallons);
    for (size_t i = first + 1; i + 1 < count_; ++i) {
      const auto &p = points_[i];
      if (last().at_ms - p.at_ms < 5000) break;
      if (round6(p.gallons - low) < margin || round6(high - p.gallons) < margin) continue;
      const double q = round4(median(first));
      return q * delta > 0 && std::fabs(q) > 0.03 ? q : NAN;
    }
    return NAN;
  }

  double regression(size_t first) const {
    const auto origin = points_[first].at_ms;
    if (count_ - first < 3 || last().at_ms - origin < 60000) return NAN;
    double t = 0, v = 0;
    for (size_t i = first; i < count_; ++i) {
      t += seconds(points_[i].at_ms - origin);
      v += points_[i].gallons;
    }
    t /= count_ - first;
    v /= count_ - first;
    double covariance = 0, variance = 0;
    for (size_t i = first; i < count_; ++i) {
      const double x = seconds(points_[i].at_ms - origin) - t;
      covariance += x * (points_[i].gallons - v);
      variance += x * x;
    }
    return -60 * covariance / variance;
  }

  void fit() {
    size_t eligible = 0;
    while (eligible < count_ && points_[eligible].at_ms < phase_since_) ++eligible;
    if (count_ - eligible < 3 || last().at_ms - points_[eligible].at_ms < 20000) eligible = 0;
    const size_t first = recent_start(eligible);
    const double q = recent(first);
    if (std::isfinite(q)) {
      const double lifetime = std::clamp(60 * 0.33 / std::fabs(q), 30.0, 120.0);
      const bool reversal = measured() && q * fit_.gpm < 0;
      fit_ = {q, lifetime, points_[first].at_ms, last().at_ms, RateMethod::Recent};
      if (reversal) {
        discard(first);
        eligible = 0;
      }
      const auto begin = within(eligible, 90000);
      const double steady = regression(begin);
      if (steady * q > 0 && std::fabs(round6(steady - q)) <= 0.08)
        fit_ = {round4(steady), lifetime, points_[begin].at_ms, last().at_ms, RateMethod::Steady};
      return;
    }
    if (fit_.method == RateMethod::Recent || fit_.method == RateMethod::Steady) return;
    auto begin = within(eligible, 300000);
    if (phase_ == RatePhase::Off && count_ - begin < 3) begin = std::max(eligible, count_ - 3);
    const double extended = regression(begin);
    if (!std::isfinite(extended)) return;
    const double rate = std::fabs(round6(extended)) <= 0.03 ? 0 : round4(extended);
    if (phase_ == RatePhase::Off && rate < 0) return;
    fit_ = {rate, 120, points_[begin].at_ms, last().at_ms, RateMethod::Extended};
  }

  static constexpr size_t kCapacity = 64;
  std::array<RatePoint, kCapacity> points_{};
  std::array<uint16_t, kCapacity * (kCapacity - 1) / 2> pairs_{};
  size_t count_ = 0;
  Fit fit_;
  RatePhase phase_ = RatePhase::Unknown;
  uint64_t phase_since_ = 0, changed_ = 0, evaluated_ = 0;
  std::optional<uint64_t> last_observation_;
  double last_volume_ = NAN;
  uint32_t attempt_ = 0, revision_ = 0, series_ = 0;
  bool initialized_ = false, retired_draw_ = false;
};

}  // namespace water_monitor
