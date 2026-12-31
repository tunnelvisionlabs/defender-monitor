#pragma once

#include "ld8001h_reader.h"

#include <cstdio>

namespace fallback {

enum class Scenario {
  Quiet, Draw, Refill, Ripple, Slope, Abrupt, Spikes,
  Lost, Single, Limit, Both, Missing, Modbus, Conflict
};

struct Input {
  bench::RadarObservation frame;
  int truth_mm;
};

// Fictional air gap in mm at 100 ms intervals. A draw increases distance.
inline int distance_mm(Scenario s, int i) {
  constexpr int ripple[] = {0, 1, 2, 3, 4, 4, 4, 3, 2, 1, 0, -1, -2, -3, -4, -4, -4, -3, -2, -1};
  switch (s) {
    case Scenario::Draw: return 800 + i / 5;
    case Scenario::Refill: return 800 - i / 10;
    case Scenario::Ripple: return 800 + ripple[i % 20];
    case Scenario::Slope: return i <= 75 ? 800 + i / 5 : 815 - (i - 75) / 5;
    case Scenario::Abrupt:
    case Scenario::Lost: return i < 75 ? 800 : 830;
    default: return 800;
  }
}

// Slots 0..149. Only the first seven scenarios have a filtered reference
// to mask. NoData marks an empty slot, never a decoded invalid reading.
inline Input input(Scenario s, int i) {
  const int truth = distance_mm(s, i);
  const bool gap = i >= 60 && i < 110;
  if ((s == Scenario::Missing && gap) || (s == Scenario::Modbus && i % 10)) {
    return {{bench::RadarProtocol::NoData}, truth};
  }

  // Decode each fixture independently so the reader's 1 Hz reporting
  // interval cannot hide repeated frames in this 10 Hz comparison.
  bench::Ld8001hReader reader;
  const uint32_t now = 2020 + i * 100;
  if (s == Scenario::Modbus) {
    // Register 1 replies with valid CRCs for 800 mm and 0 mm.
    constexpr uint8_t valid[] = {1, 3, 2, 3, 0x20, 0xB9, 0x6C};
    constexpr uint8_t invalid[] = {1, 3, 2, 0, 0, 0xB8, 0x44};
    reader.poll_due(now - 2020);
    reader.poll_due(now - 20);
    for (auto byte : gap ? invalid : valid) reader.feed(byte, now);
  } else {
    constexpr int jitter[] = {0, 1, 0, -1, 1, -1, 0};
    int raw = truth, filtered = truth;
    if (s <= Scenario::Spikes) {
      raw += jitter[i % 7];
      filtered = distance_mm(s, i >= 3 ? i - 3 : 0);
      if (s == Scenario::Spikes && (i == 30 || i == 80)) raw = 40000;
    } else if (gap) {
      filtered = 0;
      if (s == Scenario::Lost) raw = 805;
      if (s == Scenario::Single && i != 80) raw = 0;
      if (s == Scenario::Limit) raw = 40000;
      if (s == Scenario::Both) raw = 0;
    } else if (s == Scenario::Conflict && i >= 110) {
      raw = 40000;
    }
    char line[40];
    std::snprintf(line, sizeof(line), "R=%d.%03d %c=%d.%03d\n", raw / 1000, raw % 1000,
                  i % 2 ? 'R' : 'F', filtered / 1000, filtered % 1000);
    for (const char *p = line; *p; ++p) reader.feed(*p, now);
  }
  bench::RadarObservation frame;
  reader.take_observation(now, frame);
  return {frame, truth};
}

}  // namespace fallback
