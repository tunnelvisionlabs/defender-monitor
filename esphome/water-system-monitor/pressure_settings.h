#pragma once

#include <cmath>

namespace water_monitor {

// Pressures in psi. Edit the pending settings on the ESPHome loop and copy
// them at the start of each attempt so a live edit cannot change its outcome.
struct PressureSettings {
  float minimum = 30;
  float collapse = 15;
  float drop = 10;
  float engagement_max = 28;
  float fault_surge = 50;
  float shutdown_threshold = 55;
  float shutdown_rise = 10;
  float flush_dip = 32;
  float flush_rebound = 35;
  float flush_confirmation = 45;
  float idle = 15;

  // Accepted settings are exact half-psi increments. Compare the whole
  // snapshot when deciding whether an observation interval is still valid.
  bool operator==(const PressureSettings &other) const {
    return minimum == other.minimum && collapse == other.collapse && drop == other.drop &&
           engagement_max == other.engagement_max && fault_surge == other.fault_surge &&
           shutdown_threshold == other.shutdown_threshold && shutdown_rise == other.shutdown_rise &&
           flush_dip == other.flush_dip && flush_rebound == other.flush_rebound &&
           flush_confirmation == other.flush_confirmation && idle == other.idle;
  }

  // Called synchronously from a non-optimistic template number's set_action.
  // Always report the accepted value, including after a rejected request.
  template<typename Number>
  void edit(Number &number, float PressureSettings::*field, float psi) {
    PressureSettings next = *this;
    next.*field = psi;
    const bool accepted = next.valid();
    if (accepted) *this = next;
    // ESPHome 2026.11.2 would save the raw request *after* set_action even
    // if we published a correction. Re-enable saving on the next valid edit.
    number.set_restore_value(accepted);
    number.publish_state(this->*field);
  }

  // Run after template numbers have loaded preferences and before sampling.
  // Restore linked thresholds together, since either saved value may conflict
  // with the other's default. Repair only invalid settings in the live view.
  template<typename Number>
  void restore(Number &minimum_number, Number &collapse_number, Number &drop_number,
               Number &maximum_number, Number &surge_number, Number &threshold_number,
               Number &rise_number, Number &dip_number, Number &rebound_number,
               Number &confirmation_number, Number &idle_number) {
    *this = PressureSettings{};
    restore_pair(minimum_number, minimum, collapse_number, collapse);
    restore_one(drop_number, drop, 0.5f);
    restore_one(maximum_number, engagement_max);
    restore_one(surge_number, fault_surge);
    restore_one(threshold_number, shutdown_threshold, 30, 90);
    restore_one(rise_number, shutdown_rise, 0.5f);
    restore_pair(dip_number, flush_dip, idle_number, idle);
    restore_one(rebound_number, flush_rebound);
    restore_one(confirmation_number, flush_confirmation);
  }

 private:
  static bool in_range(float psi, float low = 0, float high = 100) {
    return std::isfinite(psi) && psi >= low && psi <= high && std::floor(psi * 2) == psi * 2;
  }

  static bool valid_pair(float upper, float lower) {
    return in_range(upper) && in_range(lower) && lower < upper;
  }

  bool valid() const {
    return valid_pair(minimum, collapse) && in_range(drop, 0.5f) &&
           in_range(engagement_max) && in_range(fault_surge) &&
           in_range(shutdown_threshold, 30, 90) && in_range(shutdown_rise, 0.5f) &&
           valid_pair(flush_dip, idle) && in_range(flush_rebound) && in_range(flush_confirmation);
  }

  template<typename Number>
  static void restore_pair(Number &high, float &upper, Number &low, float &lower) {
    if (valid_pair(high.state, low.state)) {
      upper = high.state;
      lower = low.state;
    } else {
      high.publish_state(upper);
      low.publish_state(lower);
    }
  }

  template<typename Number>
  static void restore_one(Number &number, float &psi, float low = 0, float high = 100) {
    if (in_range(number.state, low, high)) {
      psi = number.state;
    } else {
      number.publish_state(psi);
    }
  }
};

}  // namespace water_monitor
