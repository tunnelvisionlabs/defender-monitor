#pragma once

#include <nvs.h>
#include "esphome/core/preferences.h"
#include "refill_history.h"

namespace water_monitor {

// ESP32 boundary. Open one independent buffered preference after ESPHome
// initializes NVS. Never request a flash synchronization from the sampler.
class RefillStorage {
 public:
  RefillStorage()
      : preference_(esphome::global_preferences->make_preference<RefillRecord>(kKey, true)) {}

  bool load(RefillRecord *record) {
    if (preference_.load(record)) return true;
    // ESPHome's typed load also returns false on a truncated blob. Probe
    // the length once at boot to distinguish a rejected record from absence.
    char key[esphome::UINT32_MAX_STR_SIZE];
    esphome::uint32_to_str(key, kKey);
    size_t size = 0;
    if (nvs_get_blob(esphome::global_preferences->nvs_handle, key, nullptr, &size) == ESP_OK) {
      *record = {};  // Invalid version, never interpret a partial record.
      return true;
    }
    return false;
  }

  bool save(const RefillRecord *record) { return preference_.save(record); }

 private:
  static constexpr uint32_t kKey = 0xd30cf1a1u;
  esphome::ESPPreferenceObject preference_;
};

inline RefillStorage &refill_storage() {
  static RefillStorage storage;
  return storage;
}

}  // namespace water_monitor
