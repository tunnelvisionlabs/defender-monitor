#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace water_monitor {

struct PressurePoint {
  int32_t offset_ms;  // Relative to the trigger, negative during lead-in.
  float psi;          // NaN records a failed conversion or invalid loop current.
};

// Inspect [0, count) on the sampler loop. The startup attempt number is
// shared by both captures, with zero reserved for an empty buffer.
template<size_t Capacity>
struct PressureTrace {
  std::array<PressurePoint, Capacity> points{};
  size_t count = 0;
  uint32_t number = 0;
  bool complete = false;
};

}  // namespace water_monitor
