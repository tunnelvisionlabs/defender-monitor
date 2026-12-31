#include "radar_reporting.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <numeric>

using water_monitor::RadarReportGate;

enum Method { Mean, Trim, Reject, Overlap, Taper, Methods };
constexpr const char *names[] = {"mean", "trim", "reject", "overlap", "taper"};
using Estimates = std::array<double, Methods>;
using Block = std::array<int, 30>;

// Independent, causal references at 10 Hz. The only history is the preceding
// complete block. A rejected frame is more than 10 mm from the block median.
static Estimates evaluate(Block frames, const Estimates &last, bool first) {
  std::sort(frames.begin(), frames.end());
  const int sum = std::accumulate(frames.begin(), frames.end(), 0);
  const double mean = sum / 30.0;
  const double trim = (sum - frames.front() - frames.back()) / 28.0;
  const double median = (frames[14] + frames[15]) / 2.0;
  int kept = 0, total = 0;
  for (int mm : frames) {
    if (std::abs(mm - median) > 10) continue;
    ++kept;
    total += mm;
  }
  return {mean, trim, kept ? double(total) / kept : median,
          first ? mean : (mean + last[Mean]) / 2,
          first ? trim : (2 * trim + last[Trim]) / 3};
}

struct Profile {
  const char *name;
  double before = 0, after = 0;  // Distance slopes in mm/s.
  int period = 0;  // Ripple period in 100 ms ticks.
  bool spikes = false;

  double truth(int tick, int change) const {
    return 800 + before * std::min(tick, change) / 10 + after * std::max(0, tick - change) / 10;
  }

  int sample(int tick, int change) const {
    const double ripple = period ? 4 * std::sin(6.283185307179586 * tick / period) : 0;
    const int spike = spikes && tick % 150 == 75 ? 90 : 0;
    return std::lround(truth(tick, change) + ripple) + spike;
  }
};

struct Result {
  double error = 0, squares = 0, worst = 0;
  int n = 0, reversals = 0;
  int response = -1, settled = -1;

  double bias() const { return error / n; }
  double scatter() const { return std::sqrt(std::max(0.0, squares / n - bias() * bias())); }
};

using Results = std::array<Result, Methods>;

// The first check sees two distinct conversions. Then check once per second
// and require exactly one publication every three seconds at high pressure.
static Results replay(Profile p, int change = 900, bool trace = false) {
  RadarReportGate gate;
  gate.sample(0.800f, 0, true);
  gate.sample(0.800f, 100, false);
  assert(gate.report(30, 100).value() == 0.800f);
  Block frames{};
  Results results{};
  Estimates last{};
  last.fill(800);
  for (int tick = 1; tick <= 900; ++tick) {
    const int mm = p.sample(tick, change);
    frames[(tick - 1) % 30] = mm;
    const uint32_t now = 100 + 100 * tick;
    gate.sample(mm / 1000.0f, now, false);
    if (tick % 10) continue;
    auto report = gate.report(30, now);
    if (tick % 30) {
      assert(!report);
      continue;
    }
    auto current = evaluate(frames, last, tick == 30);
    assert(report && std::abs(*report * 1000 - current[Taper]) < 0.0002);
    current[Taper] = *report * 1000;
    const double truth = p.truth(tick, change);
    if (trace) std::printf("%s %.1fs %d %.2f/%.2f", p.name, p.period / 10.0, tick / 10, truth,
                           (truth - p.truth(tick - 30, change)) / 3);
    for (int k = 0; k < Methods; ++k) {
      auto &r = results[k];
      const double slope = (current[k] - last[k]) / 3;
      if (trace) std::printf(" %.2f/%.2f", current[k], slope);
      if (tick >= 90 && tick <= change) {
        const double error = current[k] - truth;
        ++r.n;
        r.error += error;
        r.squares += error * error;
        r.worst = std::max(r.worst, std::abs(error));
        if (slope * p.before < 0) ++r.reversals;
      }
      if (tick <= change) continue;
      // Score from the physical change. Settling is the first report in
      // the final uninterrupted run inside the new slope tolerance.
      if (r.response < 0 && (slope - p.before) / (p.after - p.before) >= 0.5)
        r.response = tick - change;
      if (std::abs(slope - p.after) > 0.15) r.settled = -1;
      else if (r.settled < 0) r.settled = tick - change;
    }
    if (trace) std::puts("");
    last = current;
  }
  return results;
}

static Results steady(Profile p, bool trace = false) {
  const auto scores = replay(p, 900, trace);
  std::printf("%s %d", p.name, p.period);
  for (auto &r : scores)
    std::printf(" %.2f/%.2f/%d/%.2f", r.bias(), r.scatter(), r.reversals, r.worst);
  std::puts("");
  return scores;
}

static void transition(Profile p, bool trace = false) {
  std::array<int, Methods> first{}, settled{};
  for (int phase = 0; phase < 30; ++phase) {
    const auto scores = replay(p, 300 + phase, trace && phase == 15);
    for (int k = 0; k < Methods; ++k) {
      assert(scores[k].response > 0 && scores[k].settled > 0);
      first[k] = std::max(first[k], scores[k].response);
      settled[k] = std::max(settled[k], scores[k].settled);
    }
  }
  std::printf("%s", p.name);
  for (int k = 0; k < Methods; ++k)
    std::printf(" %.1f/%.1f", first[k] / 10.0, settled[k] / 10.0);
  std::puts("");
  // Allow two publication periods plus a check for first response and at
  // most one additional publication beyond the baseline's 8 s worst case.
  assert(first[Taper] <= 70 && settled[Taper] <= 110);
}

int main(int argc, char **) {
  const bool trace = argc > 1;
  std::printf("Gate %zu bytes. Columns after truth in traces:", sizeof(RadarReportGate));
  for (auto name : names) std::printf(" %s", name);
  std::puts("\nSteady: bias/SD/reversals/max absolute error (mm)");
  assert(steady({"quiet"})[Taper].worst == 0);
  const auto spikes = steady({"spikes", 0, 0, 0, true});
  assert(spikes[Mean].worst == 3 && spikes[Taper].worst == 0);
  int before = 0, after = 0;
  for (int period : {17, 20, 26, 39, 52, 66, 80}) {
    const auto scores = steady({"refill", -0.5, 0, period}, trace);
    assert(scores[Taper].scatter() < scores[Mean].scatter());
    before += scores[Mean].reversals;
    after += scores[Taper].reversals;
  }
  assert(after * 2 < before);
  std::puts("Worst first response/settled seconds across 30 phases");
  transition({"small", 0, 0.5}, trace);
  transition({"reversal", -0.5, 2.5}, trace);
  transition({"stop", 2, 0}, trace);
  transition({"slower", -1.5, -0.5}, trace);
  transition({"flush", 0, 1}, trace);
  // Persistent 2 s ripple can keep both estimates outside the clean
  // transition tolerance. Do not report a settling time in that case.
  const auto noisy = replay({"noisy", -0.5, 2.5, 20}, 315, trace);
  std::printf("Reversal with ripple, settled ticks: %d %d\n", noisy[Mean].settled,
              noisy[Taper].settled);
  assert(noisy[Mean].settled < 0 && noisy[Taper].settled < 0);
}
