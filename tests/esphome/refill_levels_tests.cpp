#include "refill_levels.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using water_monitor::RefillLevels;
using Outcome = water_monitor::RefillOutcome;

static void missed_start_needs_a_sustained_rise_on_fresh_observations() {
  enum Shape { Rising, Flat, Falling, Jump, Loss };
  constexpr uint64_t start = UINT32_MAX - 12000;
  for (auto shape : {Rising, Flat, Falling, Jump, Loss}) {
    RefillLevels levels;
    levels.reset(start);
    for (int s = 0; s <= 24; s += 3) {
      const auto now = start + s * 1000;
      if (shape == Loss && s == 15) {
        levels.reset(now);
      } else {
        const double gain = shape == Flat ? 0 : shape == Falling ? -s / 30.0 :
                            shape == Jump ? (s >= 12 ? 0.8 : 0) : s / 30.0;
        levels.observe(now, 75 + gain);
      }
      assert(levels.rising() == (shape == Rising && s >= 21));
    }
  }
}

static void rising_uses_both_timing_margins_and_unrounded_gallons() {
  auto supported = [](uint64_t middle_ms, double middle, uint64_t end_ms, double last) {
    RefillLevels levels;
    levels.reset(0);
    levels.observe(0, 75);
    levels.observe(middle_ms, middle);
    levels.observe(end_ms, last);
    return levels.rising();
  };
  assert(supported(6000, 75.08, 20000, 75.30));
  assert(supported(14000, 75.22, 20000, 75.30));
  assert(!supported(5999, 75.15, 20000, 75.30));
  assert(!supported(14001, 75.15, 20000, 75.30));
  assert(!supported(6000, 75.15, 19999, 75.30));
  assert(!supported(6000, 75.15, 20000, 75.299999));
  assert(!supported(6000, 75.079999, 20000, 75.30));
  assert(!supported(6000, 75.19, 20000, 77));
  assert(supported(6000, 75.20, 20000, 77));

  RefillLevels levels;
  levels.observe(0, 75);
  for (int s = 1; s <= 45; ++s) levels.observe(s * 1000, s < 25 ? 75.4 : 75.8);
  assert(levels.rising());
  levels.observe(45001, 75.8);
  assert(!levels.rising());  // Only one step remains inside the window.
}

static void an_uncorroborated_peak_cannot_turn_a_short_stop_into_completion() {
  auto stop = [](double a, double b, double c) {
    RefillLevels levels;
    levels.observe(0, a);
    levels.observe(3000, b);
    levels.observe(6000, c);
    return levels.endpoint(6000, 97);
  };
  assert(stop(97, 97.1, 97) == Outcome::Completed);
  assert(stop(96.9, 99, 96.9) == Outcome::Interrupted);
  assert(stop(96.8, 96.9, 97) == Outcome::Unknown);
  assert(stop(96.8, 97, 97) == Outcome::Unknown);
  assert(stop(96.999999, 97, 96.999999) == Outcome::Interrupted);
}

static void elapsed_second_buckets_keep_the_newest_actual_level() {
  RefillLevels levels;
  levels.reset(1750);
  levels.observe(1750, 97);
  levels.observe(2250, 96);  // Same elapsed second despite the clock boundary.
  levels.observe(7750, 97);
  assert(levels.endpoint(7750, 97) == Outcome::Unknown);
  levels.observe(13749, 97);
  assert(levels.endpoint(13749, 97) == Outcome::Unknown);
  levels.observe(13750, 97);
  assert(levels.endpoint(19750, 97) == Outcome::Completed);
  assert(levels.endpoint(19751, 97) == Outcome::Unknown);
  assert(levels.endpoint(13750, NAN) == Outcome::Unknown);
  assert(levels.endpoint(13750, 0) == Outcome::Unknown);
}

static void completion_requires_current_support_and_a_high_pair_in_this_attempt() {
  RefillLevels levels;
  for (int s = 0; s <= 200; ++s)
    levels.observe(s * 1000, s == 110 || s == 116 ? 97 : 96);
  assert(levels.endpoint(200000, 97) == Outcome::Completed);
  assert(levels.endpoint(200001, 97) == Outcome::Interrupted);
  levels.reset(201000);
  levels.observe(201000, 96);
  assert(levels.endpoint(201000, 97) == Outcome::Unknown);
  levels.observe(207000, 96);
  assert(levels.endpoint(207000, 97) == Outcome::Interrupted);
  levels.observe(208000, NAN);
  assert(levels.endpoint(208000, 97) == Outcome::Unknown);
}

int main() {
  missed_start_needs_a_sustained_rise_on_fresh_observations();
  rising_uses_both_timing_margins_and_unrounded_gallons();
  an_uncorroborated_peak_cannot_turn_a_short_stop_into_completion();
  elapsed_second_buckets_keep_the_newest_actual_level();
  completion_requires_current_support_and_a_high_pair_in_this_attempt();
  std::puts("Refill level evidence scenarios passed");
}
