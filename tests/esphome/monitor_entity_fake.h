#pragma once

#include <string>

// Match ESPHome's cached native entity state on reconnect. Invalidating a
// binary state clears its availability but can leave its old value in RAM.
template<typename T>
struct Entity {
  T state{};
  bool valid = false;
  bool has_state() const { return valid; }
  void publish_state(T value) { state = value; valid = true; }
  void invalidate_state() { valid = false; }
};
