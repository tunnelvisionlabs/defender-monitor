#pragma once

// ESPHome template numbers load before on_boot. With optimistic disabled,
// control runs set_action first, then saves the original request if enabled.
struct TemplateNumberFake {
  explicit TemplateNumberFake(float initial) : saved(initial), state(initial) {}
  float saved, state;
  bool restore_value = true;

  void set_restore_value(bool enabled) { restore_value = enabled; }
  void publish_state(float value) { state = value; }

  template<typename Action>
  void request(float value, Action set_action) {
    set_action(value);
    if (restore_value) saved = value;
  }

  void setup() {
    restore_value = true;
    publish_state(saved);
  }
};
