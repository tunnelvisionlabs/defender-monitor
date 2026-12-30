#pragma once

#include <cstdint>
#include <initializer_list>

namespace water_monitor {

// CRC-32 over 32-bit fields in little-endian order. Include the format
// version and calibration, and exclude compiler-dependent padding.
inline uint32_t history_crc(std::initializer_list<uint32_t> words) {
  uint32_t value = 0xffffffff;
  for (auto word : words) {
    value ^= word;
    for (int i = 0; i < 32; ++i)
      value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
  }
  return ~value;
}

// ESPHome considers years from 2019 valid. The API supplies a uint32 epoch.
inline bool history_utc_valid(int64_t seconds) {
  return seconds >= 1546300800 && seconds <= UINT32_MAX;
}

}  // namespace water_monitor
