#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace water_monitor {

// Produced once at a qualifying snapshot. Times use local uptime, rate
// is net US gal/h, and resolution is the calibrated volume of one mm.
struct LossCandidate {
  double gph;
  uint64_t end_ms;
  double hours, gallons_per_mm;
};

// Fixed storage for one uninterrupted quiet period. Run synchronously on
// the monitor loop. Ineligible observations must call reset(). A new
// period carries no prior decreases into the next regression.
class LossWindow {
 public:
  bool active() const { return count_ >= 2; }
  size_t size() const { return count_; }
  double minutes() const { return active() ? (last().ms - points_[0].ms) / 60000.0 : 0; }

  // A report between checks cannot postpone a scheduled snapshot.
  uint64_t next_check_ms() const {
    return count_ ? std::min(checked_ms_ + 1000, last().ms + kInterval) : 0;
  }

  void reset() {
    count_ = 0;
    zero_ms_.reset();
  }

  // Supply current supported usable gallons, including an unchanged level.
  // Check once per second and on fresh reports. Use actual elapsed time,
  // never synthesize missed snapshots or count repeated polls as evidence.
  std::optional<LossCandidate> observe(uint64_t now_ms, double gallons, double gallons_per_mm) {
    if (!std::isfinite(gallons) || gallons < 0 || !std::isfinite(gallons_per_mm) ||
        gallons_per_mm <= 0) {
      reset();
      return {};
    }
    if (count_ && (now_ms < checked_ms_ || gallons_per_mm != resolution_ ||
                   now_ms - last().ms > 450000)) reset();
    checked_ms_ = now_ms;
    resolution_ = gallons_per_mm;

    // Use integral hundred-thousandths of a gallon so an exact 0.40 or
    // 0.30 gal difference cannot cross its boundary in floating point.
    const int64_t value = std::llround(gallons * 100000);
    for (size_t i = 0; i < std::min(count_, size_t{2}); ++i) {
      if (std::abs(value - points_[count_ - 1 - i].value) >= 40000) {
        reset();
        break;
      }
    }
    size_t old = 0;
    while (old < count_ && now_ms - points_[old].ms > 14400000) ++old;
    discard(old);
    if (count_ && now_ms - last().ms < kInterval) return {};
    if (count_ == points_.size()) discard(1);
    points_[count_++] = {now_ms, value};
    if (now_ms - points_[0].ms < kTwoHours) return {};

    // Include the point straddling the start of the tail. Jitter can
    // place it slightly more than two hours before the newest point.
    size_t tail = 0;
    while (points_[tail + 1].ms <= now_ms - kTwoHours) ++tail;
    int64_t low = value, high = value;
    for (size_t i = tail; i < count_; ++i) {
      low = std::min(low, points_[i].value);
      high = std::max(high, points_[i].value);
    }
    // Independently rounded endpoints one mm apart can differ by
    // either the floor or the ceiling of that span in snapshot units.
    // Recover the 0.0001 gal/in setting first so an exact multiple of
    // 0.00001 gal never gains a tick from binary division noise.
    const double scale_steps = std::round(resolution_ * 254000);
    const double flat_limit = std::ceil(scale_steps * 100000 / 254000);
    if (high - low <= flat_limit) {
      const double hours = (now_ms - points_[tail].ms) / 3600000.0;
      if (!zero_ms_) discard(tail);
      zero_ms_ = now_ms;
      return LossCandidate{0, now_ms, hours, resolution_};
    }
    if (points_[0].value - value < 30000 || !sustained_decline()) return {};
    const double rate = slope();
    if (!(rate > 0)) return {};
    zero_ms_.reset();
    return LossCandidate{rate, now_ms, (now_ms - points_[0].ms) / 3600000.0, resolution_};
  }

 private:
  struct Point { uint64_t ms; int64_t value; };
  static constexpr uint64_t kInterval = 300000;
  static constexpr uint64_t kTwoHours = 7200000;

  const Point &last() const { return points_[count_ - 1]; }

  void discard(size_t n) {
    if (!n) return;
    std::move(points_.begin() + n, points_.begin() + count_, points_.begin());
    count_ -= n;
  }

  bool sustained_decline() const {
    std::optional<uint64_t> first;
    for (size_t i = 1; i < count_; ++i) {
      const auto &p = points_[i];
      if (p.value >= points_[i - 1].value || (zero_ms_ && p.ms <= *zero_ms_)) continue;
      if (!first) first = p.ms;
      else if (p.ms - *first >= 1800000) return true;
    }
    return false;
  }

  // Fit an intercept and slope against actual hours since the first
  // snapshot. Center both quantities before accumulating the products.
  double slope() const {
    const auto hours = [&](size_t i) { return (points_[i].ms - points_[0].ms) / 3600000.0; };
    const auto loss = [&](size_t i) { return (points_[0].value - points_[i].value) / 100000.0; };
    double x = 0, y = 0;
    for (size_t i = 0; i < count_; ++i) {
      x += hours(i);
      y += loss(i);
    }
    x /= count_;
    y /= count_;
    double covariance = 0, variance = 0;
    for (size_t i = 0; i < count_; ++i) {
      const double dx = hours(i) - x;
      covariance += dx * (loss(i) - y);
      variance += dx * dx;
    }
    return std::round(covariance / variance * 1000) / 1000;
  }

  std::array<Point, 49> points_{};
  size_t count_ = 0;
  uint64_t checked_ms_ = 0;
  std::optional<uint64_t> zero_ms_;
  double resolution_ = 0;
};

}  // namespace water_monitor
