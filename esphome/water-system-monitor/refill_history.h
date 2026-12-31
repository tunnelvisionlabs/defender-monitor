#pragma once

#include "history_record.h"
#include "refill_watch.h"

namespace water_monitor {

enum class RecoveryStatus { Live, Restored, InvalidRecord, WaitingForInputs };

inline const char *recovery_name(RecoveryStatus status) {
  switch (status) {
    case RecoveryStatus::Live: return "live";
    case RecoveryStatus::Restored: return "restored";
    case RecoveryStatus::InvalidRecord: return "invalid_record";
    default: return "waiting_for_inputs";
  }
}

// Integer steps avoid persisting platform-specific floating point layouts.
// The start volume and grace periods never determine whether a fill reached full.
struct RefillCalibration {
  uint32_t empty_mm, scale_10000, full_tenths, tolerance_tenths;

  static RefillCalibration current(const TankVolume &tank, const RefillCycle &cycle) {
    return {static_cast<uint32_t>(tank.empty_mm()),
            static_cast<uint32_t>(std::lround(tank.gallons_per_inch() * 10000)),
            static_cast<uint32_t>(std::lround(cycle.full.value() * 10)),
            static_cast<uint32_t>(std::lround(cycle.tolerance.value() * 10))};
  }

  bool valid() const {
    return empty_mm >= 150 && empty_mm <= 40000 && scale_10000 > 0 && scale_10000 <= 1000000 &&
           full_tenths > tolerance_tenths && full_tenths <= 100000 && tolerance_tenths <= 1000;
  }

  bool operator==(const RefillCalibration &other) const {
    return empty_mm == other.empty_mm && scale_10000 == other.scale_10000 &&
           full_tenths == other.full_tenths && tolerance_tenths == other.tolerance_tenths;
  }
};

// One ESP32 NVS blob. Zero UTC explicitly records a verified but undated
// completion. There is no representation of a request, alarm, or deadline.
struct RefillRecord {
  static constexpr uint32_t kVersion = 0x52460001;
  uint32_t version;
  RefillCalibration calibration;
  uint32_t utc, checksum;

  uint32_t crc() const {
    return history_crc({version, calibration.empty_mm, calibration.scale_10000,
                        calibration.full_tenths, calibration.tolerance_tenths, utc});
  }
};

static_assert(sizeof(RefillRecord) == 28, "Unexpected refill history layout");

class RefillHistory {
  using Status = RecoveryStatus;

 public:
  // Read once on boot after the calibration numbers restore. A failed
  // read leaves supervision independent of storage and the clock.
  template<typename Store>
  void restore(Store &store, RefillCalibration calibration) {
    *this = {};
    RefillRecord saved{};
    if (!store.load(&saved)) return;
    if (saved.version != RefillRecord::kVersion || saved.checksum != saved.crc() ||
        !calibration.valid() || !(calibration == saved.calibration) ||
        (saved.utc && !history_utc_valid(saved.utc))) {
      status_ = restored_ = Status::InvalidRecord;
      return;
    }
    if (saved.utc) utc_ = saved.utc;
    status_ = restored_ = Status::Restored;
  }

  // Call from the local loop after supervision. Pass trusted Unix seconds
  // or no value. Only uninterrupted uptime in this boot can date a new
  // endpoint. Store::save copies the record to a buffer without a sync.
  template<typename Store>
  void update(uint64_t now_ms, std::optional<int64_t> utc_seconds, const RefillCycle &cycle,
              const RefillWatch &watch, const PressureLoop &pressure, RefillCalibration calibration,
              Store &store) {
    if (utc_seconds && !history_utc_valid(*utc_seconds)) utc_seconds.reset();
    if (!endpoint_ && utc_ && utc_seconds && *utc_ > *utc_seconds) {
      utc_.reset();
      restored_ = Status::InvalidRecord;
    }
    if (watch.live()) reconciled_ = true;
    status_ = watch.live() ? Status::Live : reconciled_ ? Status::WaitingForInputs : restored_;

    const auto &run = cycle.result();
    // Preserve the tank geometry at the trigger across a later edit while
    // waiting for a possible tied report. This does not queue a write.
    if (cycle.pending_stop() && !stop_calibration_) stop_calibration_ = calibration;
    if (run.outcome == RefillOutcome::Completed && run.endpoint_ms &&
        run.endpoint_ms != endpoint_) {
      endpoint_ = run.endpoint_ms;
      utc_.reset();
      if (stop_calibration_) calibration = *stop_calibration_;
      calibration.full_tenths = std::lround(cycle.attempt_full() * 10);
      calibration.tolerance_tenths = std::lround(cycle.attempt_tolerance() * 10);
      identity_ = calibration;
      pending_ = true;
    }
    if (!cycle.pending_stop()) stop_calibration_.reset();
    if (endpoint_ && !utc_ && utc_seconds && now_ms >= *endpoint_) {
      const auto elapsed = static_cast<int64_t>((now_ms - *endpoint_) / 1000);
      if (history_utc_valid(*utc_seconds - elapsed)) {
        utc_ = *utc_seconds - elapsed;
        pending_ = true;
      }
    }
    if (!pending_ || pressure.startup().active() || pressure.shutdown().active()) return;
    // A failed write loses durability, never live evidence. Do not retry
    // at loop frequency. A new completion or a newly known date can save.
    pending_ = false;
    if (!identity_.valid()) return;
    RefillRecord record{RefillRecord::kVersion, identity_, static_cast<uint32_t>(utc_.value_or(0)), 0};
    record.checksum = record.crc();
    store.save(&record);
  }

  std::optional<int64_t> utc() const { return utc_; }
  Status status() const { return status_; }

  template<typename Sensor, typename Text>
  void publish(Sensor &last, Text &status) const {
    const float value = utc_ ? static_cast<float>(*utc_) : NAN;
    if (!last.has_state() || (last.state != value &&
        !(std::isnan(value) && std::isnan(last.state)))) last.publish_state(value);
    const auto *name = recovery_name(status_);
    if (!status.has_state() || status.state != name) status.publish_state(name);
  }

 private:
  std::optional<uint64_t> endpoint_;
  std::optional<int64_t> utc_;
  RefillCalibration identity_{};
  std::optional<RefillCalibration> stop_calibration_;
  Status restored_ = Status::WaitingForInputs, status_ = Status::WaitingForInputs;
  bool pending_ = false, reconciled_ = false;
};

inline RefillHistory &refill_history() {
  static RefillHistory history;
  return history;
}

}  // namespace water_monitor
