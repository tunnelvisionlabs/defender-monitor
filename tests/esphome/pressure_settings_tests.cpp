#include "pressure_settings.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using water_monitor::PressureSettings;

// Model the template number boundary, including the preference write that
// follows set_action. Merely publishing a correction cannot prevent that write.
struct Number {
  float saved;
  float state = saved;
  bool restore_value = true;

  void set_restore_value(bool enabled) { restore_value = enabled; }
  void publish_state(float value) { state = value; }
  void control(PressureSettings &settings, float PressureSettings::*field, float value) {
    settings.edit(*this, field, value);
    if (restore_value) saved = value;
  }
  void setup() {
    restore_value = true;
    publish_state(saved);
  }
};

struct Configuration {
  Number minimum{30}, collapse{15}, drop{10}, maximum{28}, surge{50};
  Number threshold{55}, rise{10};
  Number dip{32}, rebound{35}, confirmation{45}, idle{15};

  PressureSettings boot() {
    minimum.setup();
    collapse.setup();
    drop.setup();
    maximum.setup();
    surge.setup();
    threshold.setup();
    rise.setup();
    dip.setup();
    rebound.setup();
    confirmation.setup();
    idle.setup();
    PressureSettings settings;
    settings.restore(minimum, collapse, drop, maximum, surge, threshold, rise,
                     dip, rebound, confirmation, idle);
    return settings;
  }
};

static void rejected_edits_preserve_the_display_and_the_next_offline_boot() {
  Configuration config;
  auto settings = config.boot();
  config.collapse.control(settings, &PressureSettings::collapse, 0);
  config.minimum.control(settings, &PressureSettings::minimum, 0.5f);
  assert(settings.minimum == 0.5f && config.minimum.state == 0.5f);
  assert(settings.collapse == 0 && config.collapse.state == 0);
  config.minimum.control(settings, &PressureSettings::minimum, 0);
  config.collapse.control(settings, &PressureSettings::collapse, 0.5f);
  assert(settings.minimum == 0.5f && config.minimum.state == 0.5f);
  assert(settings.collapse == 0 && config.collapse.state == 0);

  config.drop.control(settings, &PressureSettings::drop, 0.5f);
  config.drop.control(settings, &PressureSettings::drop, 0);
  assert(settings.drop == 0.5f && config.drop.state == 0.5f);
  config.maximum.control(settings, &PressureSettings::engagement_max, 100);
  config.surge.control(settings, &PressureSettings::fault_surge, 52);
  const float invalid[] = {-0.5f, 100.5f, 49.75f, NAN, INFINITY};
  for (float psi : invalid) {
    config.surge.control(settings, &PressureSettings::fault_surge, psi);
    assert(settings.fault_surge == 52 && config.surge.state == 52);
  }

  settings = config.boot();
  assert(settings.minimum == 0.5f && settings.collapse == 0);
  assert(settings.drop == 0.5f && settings.engagement_max == 100 && settings.fault_surge == 52);
}

static void accepting_the_next_edit_resumes_saving_without_a_restart() {
  Configuration config;
  auto settings = config.boot();
  config.collapse.control(settings, &PressureSettings::collapse, 31);
  assert(config.collapse.state == 15);
  config.minimum.control(settings, &PressureSettings::minimum, 32);
  config.collapse.control(settings, &PressureSettings::collapse, 31);
  assert(settings.collapse == 31 && config.collapse.state == 31);
  settings = config.boot();
  assert(settings.minimum == 32 && settings.collapse == 31);
}

static void invalid_preferences_fall_back_without_losing_independent_settings() {
  Configuration config;
  config.minimum.saved = 20;
  config.collapse.saved = 21;
  config.drop.saved = NAN;
  config.maximum.saved = 0;
  config.surge.saved = 52.5f;
  config.threshold.saved = 25;
  config.rise.saved = 0;
  config.dip.saved = 25;
  config.idle.saved = 25;
  config.rebound.saved = 40;
  config.confirmation.saved = 45.25f;
  const auto settings = config.boot();
  assert(settings.minimum == 30 && config.minimum.state == 30);
  assert(settings.collapse == 15 && config.collapse.state == 15);
  assert(settings.drop == 10 && config.drop.state == 10);
  assert(settings.engagement_max == 0 && settings.fault_surge == 52.5f);
  assert(settings.shutdown_threshold == 55 && config.threshold.state == 55);
  assert(settings.shutdown_rise == 10 && config.rise.state == 10);
  assert(settings.flush_dip == 32 && config.dip.state == 32);
  assert(settings.idle == 15 && config.idle.state == 15);
  assert(settings.flush_rebound == 40 && settings.flush_confirmation == 45);
}

static void shutdown_limits_reject_outliers_and_survive_offline_restarts() {
  Configuration config;
  auto settings = config.boot();
  config.threshold.control(settings, &PressureSettings::shutdown_threshold, 30);
  config.rise.control(settings, &PressureSettings::shutdown_rise, 0.5f);
  config.threshold.control(settings, &PressureSettings::shutdown_threshold, 29.5f);
  config.rise.control(settings, &PressureSettings::shutdown_rise, 0);
  assert(config.threshold.state == 30 && config.rise.state == 0.5f);
  settings = config.boot();
  assert(settings.shutdown_threshold == 30 && settings.shutdown_rise == 0.5f);

  config.threshold.control(settings, &PressureSettings::shutdown_threshold, 90);
  config.rise.control(settings, &PressureSettings::shutdown_rise, 100);
  config.threshold.control(settings, &PressureSettings::shutdown_threshold, 90.5f);
  config.rise.control(settings, &PressureSettings::shutdown_rise, 100.5f);
  assert(config.threshold.state == 90 && config.rise.state == 100);
  settings = config.boot();
  assert(settings.shutdown_threshold == 90 && settings.shutdown_rise == 100);
}

static void offline_boot_preserves_the_flush_pair_independently_of_startup_collapse() {
  Configuration config;
  auto settings = config.boot();
  config.idle.control(settings, &PressureSettings::idle, 0);
  config.dip.control(settings, &PressureSettings::flush_dip, 0.5f);
  config.rebound.control(settings, &PressureSettings::flush_rebound, 40);
  config.confirmation.control(settings, &PressureSettings::flush_confirmation, 100);
  assert(settings.idle == 0 && settings.flush_dip == 0.5f);
  assert(settings.flush_rebound == 40 && settings.flush_confirmation == 100);

  config.idle.control(settings, &PressureSettings::idle, 0.5f);
  config.dip.control(settings, &PressureSettings::flush_dip, 0);
  config.rebound.control(settings, &PressureSettings::flush_rebound, 39.75f);
  config.confirmation.control(settings, &PressureSettings::flush_confirmation, 100.5f);
  assert(config.idle.state == 0 && config.dip.state == 0.5f);
  assert(config.rebound.state == 40 && config.confirmation.state == 100);
  settings = config.boot();
  assert(settings.flush_dip == 0.5f && settings.idle == 0 && settings.collapse == 15);
  assert(settings.flush_rebound == 40 && settings.flush_confirmation == 100);
}

int main() {
  rejected_edits_preserve_the_display_and_the_next_offline_boot();
  accepting_the_next_edit_resumes_saving_without_a_restart();
  invalid_preferences_fall_back_without_losing_independent_settings();
  shutdown_limits_reject_outliers_and_survive_offline_restarts();
  offline_boot_preserves_the_flush_pair_independently_of_startup_collapse();
  std::puts("Pressure settings scenarios passed");
}
