#pragma once

#include "esphome/core/preferences.h"
#include "loss_history.h"

namespace water_monitor {

// Construct after ESPHome initializes preferences. Each key retains one
// complete revision. The normal preference flush controls durability.
class LossStorage {
 public:
  LossStorage()
      : slots_{esphome::global_preferences->make_preference<LossRecord>(0xd30cf1a2u, true),
               esphome::global_preferences->make_preference<LossRecord>(0xd30cf1a3u, true)} {}

  bool load(unsigned slot, LossRecord *record) { return slots_[slot].load(record); }
  bool save(unsigned slot, const LossRecord *record) { return slots_[slot].save(record); }

 private:
  esphome::ESPPreferenceObject slots_[2];
};

inline LossStorage &loss_storage() {
  static LossStorage storage;
  return storage;
}

}  // namespace water_monitor
