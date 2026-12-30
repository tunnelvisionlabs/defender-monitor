#pragma once

#include "loss_history.h"
#include "template_number_fake.h"

// Model independently buffered preference keys and a power interruption
// during replacement of one blob. Only complete durable data survives.
struct LossStoreFake {
  using Record = water_monitor::LossRecord;
  std::array<std::optional<Record>, 2> durable{}, pending{};
  unsigned saves = 0, latest = 0;
  bool fail_load = false, fail_save = false;

  bool load(unsigned slot, Record *record) const {
    const auto &value = pending.at(slot) ? pending[slot] : durable[slot];
    if (fail_load || !value) return false;
    *record = *value;
    return true;
  }

  bool save(unsigned slot, const Record *record) {
    ++saves;
    if (fail_save) return false;
    pending.at(slot) = *record;
    latest = slot;
    return true;
  }

  void sync() {
    for (unsigned i = 0; i < 2; ++i)
      if (pending[i]) durable[i] = pending[i];
    pending = {};
  }

  void power_cut() { pending = {}; }

  void torn_write() {
    durable[latest] = pending[latest];
    durable[latest].value().checksum ^= 1;
    power_cut();
  }
};
