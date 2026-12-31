#pragma once

#include "pressure_loop.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

// Offsets are relative to the observed rise. Cross millis() wrap mid-attempt.
struct Replay {
  using State = water_monitor::StartupRecognition::State;
  water_monitor::PressureLoop loop;
  uint32_t rise = UINT32_MAX - 5000;
  uint32_t next = 0;

  Replay() {
    for (uint32_t age = 2050; age; age -= 50) loop.update(0.48f, rise - age);
    assert(loop.recognition().state == State::Waiting);
  }

  water_monitor::PressureReading sample(float psi) {
    const auto reading = loop.update(0.48f + 0.0192f * psi, rise + next);
    next += 50;
    return reading;
  }

  void through(uint32_t end, float psi) {
    while (next <= end) sample(psi);
  }

  void engage() {
    through(3950, 38);
    assert(loop.recognition().state == State::Starting);
    through(4000, 28);
    assert(loop.recognition().state == State::Engaged);
    assert(loop.recognition().engagement_ms == 4000);
  }

  void run(float psi = 40) {
    engage();
    through(15000, psi);
    assert(loop.recognition().state == State::Running);
  }

  void retry() {
    through(next + 2000, 7);
    rise += next;
    next = 0;
    assert(sample(20).event == water_monitor::PressureStartup::Event::Started);
  }
};
