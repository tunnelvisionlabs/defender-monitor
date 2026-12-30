#pragma once

#include <ArduinoJson.h>

#include <cmath>

#include "pressure_trace.h"

namespace water_monitor {

// Serialize one snapshot on the sampler loop. Never return a partially
// recorded trace or combine two traces in one ESPHome API response.
template<size_t Capacity>
void write_pressure_trace(ArduinoJson::JsonObject root,
                          const PressureTrace<Capacity> &trace,
                          bool recording = false) {
  root["number"] = trace.number;
  root["status"] = trace.number == 0 ? "Waiting" : recording ? "Recording" :
                   trace.complete ? "Complete" : "Incomplete";
  if (!trace.number || recording) return;
  root["count"] = trace.count;
  auto times = root["offset_ms"].to<ArduinoJson::JsonArray>();
  auto values = root["psi"].to<ArduinoJson::JsonArray>();
  for (size_t i = 0; i < trace.count; ++i) {
    const auto &p = trace.points[i];
    times.add(p.offset_ms);
    if (std::isfinite(p.psi)) {
      values.add(std::round(p.psi * 100.0f) / 100.0f);
    } else {
      values.add(nullptr);
    }
  }
}

}  // namespace water_monitor
