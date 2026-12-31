#pragma once

#include "history_record.h"
#include "loss_window.h"
#include "tank_volume.h"

namespace water_monitor {

// Two alternating records protect the previous confirmation during a
// torn write. Only tank geometry affects the meaning of net loss. UTC
// is Unix seconds, with zero reserved for an undated confirmation.
struct LossRecord {
  static constexpr uint32_t kVersion = 0x4c530001;
  uint32_t version, sequence, empty_mm, scale_10000;
  int32_t milli_gph;
  uint32_t utc, checksum;

  uint32_t crc() const {
    return history_crc({version, sequence, empty_mm, scale_10000,
                        static_cast<uint32_t>(milli_gph), utc});
  }

  bool compatible(const TankVolume &tank) const {
    return version == kVersion && checksum == crc() && milli_gph >= 0 &&
           empty_mm && empty_mm == tank.empty_mm() && scale_10000 &&
           scale_10000 == std::lround(tank.gallons_per_inch() * 10000) &&
           (!utc || history_utc_valid(utc));
  }
};

static_assert(sizeof(LossRecord) == 28, "Unexpected loss history layout");

class LossHistory {
 public:
  // Once per boot after calibration restoration. Start a new monotonic
  // save interval at boot. Loading a record never starts a quiet window.
  template<typename Store>
  void restore(Store &store, const TankVolume &tank) {
    *this = {};
    revision_ = tank.level().revision;
    for (unsigned slot = 0; slot < 2; ++slot) {
      LossRecord record{};
      if (!store.load(slot, &record) || !record.compatible(tank)) continue;
      // Sequence numbers order undated events and survive a counter wrap.
      if (std::isfinite(rate_) && record.sequence - sequence_ >= 0x80000000u) continue;
      next_slot_ = 1 - slot;
      sequence_ = record.sequence;
      rate_ = record.milli_gph / 1000.0;
      utc_ = saved_utc_ = record.utc;
    }
  }

  // On the sampler loop after LossMonitor::update, including while
  // measurement is paused. Process a new endpoint before testing the
  // hourly limit. Store::save submits a buffered copy, never a flash sync.
  template<typename Store>
  void update(uint64_t now_ms, std::optional<int64_t> utc_seconds,
              const std::optional<LossCandidate> &candidate, const TankVolume &tank,
              bool capturing, Store &store) {
    if (tank.level().revision != revision_) {
      // Discard both live and pending evidence. Keep the slot order so a
      // subsequent save still leaves the previous complete record intact.
      revision_ = tank.level().revision;
      rate_ = NAN;
      endpoint_.reset();
      anchor_.reset();
      utc_ = saved_utc_ = 0;
      pending_change_ = false;
      retry_ms_ = 0;
    }
    if (candidate && candidate->end_ms <= now_ms &&
        (!endpoint_ || candidate->end_ms > *endpoint_)) confirm(*candidate);
    if (!std::isfinite(rate_)) return;

    if (utc_seconds && history_utc_valid(*utc_seconds)) {
      if (endpoint_ && !utc_ && now_ms >= *endpoint_) {
        const int64_t at = *utc_seconds - static_cast<int64_t>((now_ms - *endpoint_) / 1000);
        if (history_utc_valid(at)) utc_ = static_cast<uint32_t>(at);
      } else if (!endpoint_ && !anchor_ && utc_ && *utc_seconds >= utc_) {
        // Use wall time only to bridge the power interruption. Once
        // anchored, subsequent clock corrections cannot change the age.
        anchor_ = now_ms;
        age_at_anchor_ms_ = static_cast<uint64_t>(*utc_seconds - utc_) * 1000;
      }
    }

    if (capturing || now_ms < retry_ms_) return;
    // Endpoints order confirmations. A corrected clock can date a fresh
    // confirmation earlier than the saved one, even after a reboot.
    if (!pending_change_ && (!utc_ || utc_ == saved_utc_ || now_ms < submitted_ms_ ||
                             now_ms - submitted_ms_ < 3600000)) return;

    LossRecord record{LossRecord::kVersion, sequence_ + 1,
                      static_cast<uint32_t>(tank.empty_mm()),
                      static_cast<uint32_t>(std::lround(tank.gallons_per_inch() * 10000)),
                      static_cast<int32_t>(std::lround(rate_ * 1000)), utc_, 0};
    record.checksum = record.crc();
    if (!store.save(next_slot_, &record)) {
      retry_ms_ = now_ms + 60000;  // Avoid retrying at sampler frequency.
      return;
    }
    next_slot_ ^= 1;
    sequence_ = record.sequence;
    submitted_ms_ = now_ms;
    saved_utc_ = utc_;
    pending_change_ = false;
  }

  // US gal/h and whole elapsed minutes. Either can be unknown (NaN).
  // Restoring a rate without trustworthy time leaves only its age unknown.
  double gph() const { return rate_; }
  double age_minutes(uint64_t now_ms) const {
    if (!anchor_ || now_ms < *anchor_) return NAN;
    return (age_at_anchor_ms_ + (now_ms - *anchor_)) / 60000;
  }

  template<typename Sensor>
  void publish(uint64_t now_ms, Sensor &rate, Sensor &age) const {
    auto send = [](Sensor &sensor, float value) {
      if (!sensor.has_state() || (sensor.state != value &&
          !(std::isnan(sensor.state) && std::isnan(value)))) sensor.publish_state(value);
    };
    send(rate, rate_);
    send(age, age_minutes(now_ms));
  }

 private:
  void confirm(const LossCandidate &candidate) {
    const double next = candidate.gph;
    if (!std::isfinite(next) || next < 0) return;
    // Express the calibrated mm in exact control steps before dividing.
    // For example 2.794 / 25.4 can round just above the 0.110 gal edge.
    const double resolution = std::round(candidate.gallons_per_mm * 254000) / 254000;
    const double change = std::round(std::abs(next - rate_) * candidate.hours * 1e6) / 1e6;
    if (!std::isfinite(rate_) || (next != rate_ &&
        (next == 0 || rate_ == 0 || change >= resolution))) {
      rate_ = next;
      pending_change_ = true;
      retry_ms_ = 0;
    }
    endpoint_ = anchor_ = candidate.end_ms;
    age_at_anchor_ms_ = 0;
    utc_ = 0;
  }

  double rate_ = NAN;
  std::optional<uint64_t> endpoint_, anchor_;
  uint64_t age_at_anchor_ms_ = 0, submitted_ms_ = 0, retry_ms_ = 0;
  uint32_t revision_ = 0, sequence_ = 0, utc_ = 0, saved_utc_ = 0;
  unsigned next_slot_ = 0;
  bool pending_change_ = false;
};

inline LossHistory &loss_history() {
  static LossHistory history;
  return history;
}

}  // namespace water_monitor
