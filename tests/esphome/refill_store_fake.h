#pragma once

#include "refill_history.h"

#include <optional>

// Boot reads see only the last durable record. The preferences backend
// buffers its own copy until an ordinary sync. A power cut loses pending.
struct RefillStoreFake {
  std::optional<water_monitor::RefillRecord> durable, pending;
  unsigned saves = 0;
  bool fail_load = false, fail_save = false;

  bool load(water_monitor::RefillRecord *record) const {
    if (fail_load || !durable) return false;
    *record = *durable;
    return true;
  }

  bool save(const water_monitor::RefillRecord *record) {
    ++saves;
    if (fail_save) return false;
    pending = *record;
    return true;
  }

  void sync() {
    if (pending) durable = pending;
    pending.reset();
  }
};
