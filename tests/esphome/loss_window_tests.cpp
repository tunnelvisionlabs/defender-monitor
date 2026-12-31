#include "loss_window.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace water_monitor;

constexpr double resolution = 2.794 / 25.4;  // US gallons per mm

static void a_six_hour_decline_confirms_at_two_hours_and_retains_at_most_four() {
  LossWindow exact, radar;
  constexpr uint64_t start = UINT32_MAX - 1000;
  double peak = 0, squared = 0;
  int count = 0;
  for (int s = 0; s <= 21600; ++s) {
    const uint64_t now = start + s * 1000;
    const int k = s / 300;
    const double v = 80 - 0.025 * k;
    const auto a = exact.observe(now, v, resolution);
    // Quantize milligallons to the nearest mm, taking exact half-steps
    // to the higher level independently of floating-point division.
    const int mm = (80000 - 25 * k + 55) / 110;
    const auto b = radar.observe(now, mm * resolution, resolution);
    assert(exact.active() == (s >= 300) && radar.active() == exact.active());
    assert(exact.size() <= 49 && radar.size() <= 49);
    if (s % 300 == 0) {
      assert(exact.size() == static_cast<size_t>(std::min(k + 1, 49)));
      assert(exact.minutes() == std::min(k * 5, 240));
    } else if (s > 14400) {
      assert(exact.size() == 48 && exact.minutes() == 235);
    }
    if (s < 7200 || s % 300 != 0) {
      assert(!a && !b);
      continue;
    }
    assert(a && b && a->gph == 0.300 && b->gph > 0);
    assert(a->end_ms == now && b->end_ms == now);
    assert(a->hours == std::min(s, 14400) / 3600.0 && b->hours == a->hours);
    assert(a->gallons_per_mm == resolution && b->gallons_per_mm == resolution);
    const double error = b->gph - 0.300;
    peak = std::max(peak, std::abs(error));
    squared += error * error;
    ++count;
    if (s == 7200 || s == 21600)
      std::printf("%d min: exact %.3f, nearest mm %.3f, error %+.3f US gal/h\n",
                  s / 60, a->gph, b->gph, error);
  }
  assert(count == 49);
  std::printf("Nearest mm, %d confirmations: peak %.4f, RMS %.4f US gal/h\n",
              count, peak, std::sqrt(squared / count));
}

static void sampling_uses_actual_elapsed_time_and_never_backfills_a_gap() {
  LossWindow window;
  for (uint64_t t : {0, 1, 50, 100, 299999}) {
    assert(!window.observe(t, 80, resolution));
    assert(!window.active() && window.minutes() == 0 && window.size() == 1);
  }
  window.observe(300000, 80, resolution);
  assert(window.active() && window.minutes() == 5);
  window.observe(750000, 80, resolution);  // Exactly 450 s after the last snapshot.
  assert(window.size() == 3 && window.minutes() == 12.5);
  window.observe(1201000, 80, resolution);
  assert(!window.active() && window.minutes() == 0 && window.size() == 1);
  window.observe(1501000, 80, resolution);
  assert(window.active());
  window.observe(1502000, 80, 0.12);
  assert(!window.active() && window.size() == 1);
  window.observe(1802000, 80, 0.12);
  assert(window.active());
  assert(!window.observe(1803000, NAN, 0.12));
  assert(!window.active() && window.size() == 0 && window.minutes() == 0);
}

static void draws_and_refills_interrupt_against_either_snapshot_even_between_ticks() {
  for (int sign : {-1, 1}) {
    for (double change : {0.39999, 0.40, 0.399996}) {
      LossWindow window;
      window.observe(0, 80, resolution);
      window.observe(300000, 80 + sign * 0.20, resolution);
      window.observe(600000, 80 + sign * change, resolution);
      // The third point is close to its predecessor but the first point
      // can still expose a draw. Compare at five-decimal precision.
      const bool continuous = change == 0.39999;
      assert(window.active() == continuous);
      assert(window.size() == (continuous ? 3u : 1u));
      assert(window.minutes() == (continuous ? 10 : 0));
    }
    LossWindow window;
    window.observe(0, 80, resolution);
    window.observe(300000, 80 + sign * 0.20, resolution);
    window.observe(301000, 80 - sign * 0.20, resolution);
    assert(!window.active() && window.size() == 1);
    window.observe(600000, 80 - sign * 0.20, resolution);
    assert(!window.active());
    window.observe(601000, 80 - sign * 0.20, resolution);
    assert(window.active() && window.minutes() == 5);
  }
}

static void two_separated_decreases_and_a_positive_slope_are_required() {
  auto steps = [](int second, double decline, double first) {
    LossWindow window;
    for (int t = 0; t < 1800; t += 300) window.observe(t * 1000, 80, resolution);
    for (int t = 1800; t < 3500; t += 360)
      window.observe(t * 1000, 80 - first, resolution);
    window.observe(second * 1000, 80 - decline, resolution);
    for (int t = 3900; t < 7200; t += 300)
      window.observe(t * 1000, 80 - decline, resolution);
    return window.observe(7200000, 80 - decline, resolution);
  };
  assert(!steps(3600, 0.30, 0));  // One isolated step at 60 min.
  assert(!steps(3599, 0.30, 0.15));
  assert(!steps(3600, 0.29999, 0.15));
  const auto loss = steps(3600, 0.30, 0.15);
  // Fitting these unevenly spaced steps gives 0.187467 gal/h. Just
  // dividing the endpoint difference by the duration would give 0.15.
  assert(loss && loss->gph == 0.187 && loss->hours == 2);

  // A long low stretch followed by recovery has a rising fitted level
  // despite the final dip and a qualifying difference between endpoints.
  LossWindow window;
  for (int k = 0; k < 24; ++k) {
    const int depth = std::clamp(std::min(k, 14 - k), 0, 3);
    window.observe(k * 300000, 80 - 0.19 * depth, resolution);
  }
  assert(!window.observe(7200000, 79.70, resolution));
}

static void zero_uses_the_calibrated_range_and_the_snapshot_before_the_cutoff() {
  for (double scale : {resolution, 0.15}) {
    for (double span : {scale - 0.00001, scale, scale + 0.00001}) {
      LossWindow window;
      for (int k = 0; k < 24; ++k)
        window.observe(k * 300000, k == 12 ? 80 - span : 80, scale);
      const auto candidate = window.observe(7200000, 80, scale);
      assert(candidate.has_value() == (span <= scale));
      if (candidate) assert(candidate->gph == 0);
    }
  }
  LossWindow window;
  window.observe(0, 80, resolution);
  for (int k = 1; k < 24; ++k) window.observe(k * 300000, 79.8, resolution);
  // At 7300 s the last observation before the 100 s cutoff is still
  // the original 80 gal. The next eligible snapshot moves it out.
  assert(!window.observe(7300000, 79.8, resolution));
  const auto flat = window.observe(7600000, 79.8, resolution);
  assert(flat && flat->gph == 0 && flat->hours == 7300 / 3600.0);
  assert(window.minutes() == 7300 / 60.0);
}

static void a_one_mm_span_is_flat_regardless_of_endpoint_rounding() {
  auto flat = [](double gallons_per_mm, double high, double low) {
    LossWindow window;
    for (int k = 0; k < 24; ++k)
      window.observe(k * 300000, k % 2 ? low : high, gallons_per_mm);
    const auto result = window.observe(7200000, high, gallons_per_mm);
    return result && result->gph == 0;
  };
  // One mm is 10979.53 or 10000.39 snapshot units respectively.
  // Exercise both rounding directions, including a scale where rounding
  // the resolution to the nearest unit would still reject some pairs.
  for (double scale : {2.7888, 2.5401}) {
    const double increment = scale / 25.4;
    for (int height = 600; height < 730; ++height)
      assert(flat(increment, height * increment, (height - 1) * increment));
    const double limit = scale == 2.7888 ? 0.10980 : 0.10001;
    assert(flat(increment, 80, 80 - limit));
    assert(!flat(increment, 80, 80 - limit - 0.00001));
  }
}

static void renewed_loss_needs_both_decreases_after_the_last_zero_confirmation() {
  LossWindow window;
  for (int k = 0; k <= 62; ++k) {
    double v = 80 - 0.025 * std::min(k, 24);
    if (k >= 50) v -= 0.05;
    if (k >= 56) v -= 0.20;
    if (k >= 62) v -= 0.10;
    const auto result = window.observe(k * 300000, v, resolution);
    if (k == 43) assert(result && result->gph > 0);
    if (k >= 44 && k <= 55) {
      // At 44 the tail starts at 20 and spans only 0.10 gal. Only the
      // transition retires old points. Later zeros refresh the cutoff.
      assert(result && result->gph == 0 && result->end_ms == uint64_t(k) * 300000);
      assert(window.minutes() == (k - 20) * 5);
    }
    if (k >= 56 && k < 62) assert(!result);  // The drop at 50 is ineligible.
    if (k == 62) assert(result && result->gph > 0 && result->hours == 3.5);
  }
}

int main() {
  a_six_hour_decline_confirms_at_two_hours_and_retains_at_most_four();
  sampling_uses_actual_elapsed_time_and_never_backfills_a_gap();
  draws_and_refills_interrupt_against_either_snapshot_even_between_ticks();
  two_separated_decreases_and_a_positive_slope_are_required();
  zero_uses_the_calibrated_range_and_the_snapshot_before_the_cutoff();
  a_one_mm_span_is_flat_regardless_of_endpoint_rounding();
  renewed_loss_needs_both_decreases_after_the_last_zero_confirmation();
  std::puts("Quiet loss window scenarios passed");
}
