#include "radar_fallback_inputs.h"
#include "radar_reporting.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>

using bench::RadarObservation;
using bench::RadarProtocol;
using fallback::Scenario;

constexpr int begin_loss = 60, end_loss = 110;
using History = std::array<RadarObservation, 150>;

static int mm(float metres) { return std::lround(metres * 1000); }

// Experimental policy for just the 100 ms ASCII grid. Only the visible prefix
// of the replay is populated. No held-out measurements enter the candidate.
static int guarded(const History &h, int i) {
  int last = i;
  while (last >= 0 && !std::isfinite(h[last].filtered_metres)) --last;
  if (last < 20 || i - last < 5 || i - last > 30) return 0;
  for (int j = last - 20; j <= last; ++j)
    if (!std::isfinite(h[j].filtered_metres)) return 0;
  const int anchor = mm(h[last].filtered_metres);
  const double trend = (anchor - mm(h[last - 20].filtered_metres)) / 20.0;
  std::array<int, 5> raw{};
  for (int k = 0; k < 5; ++k) {
    const int j = i - 4 + k;
    if (h[j].protocol != RadarProtocol::Ascii || !std::isfinite(h[j].raw_metres)) return 0;
    raw[k] = mm(h[j].raw_metres);
    if (k && std::abs(raw[k] - raw[k - 1]) > 4) return 0;
    if (std::abs(raw[k] - anchor - trend * (j - last)) > 8) return 0;
  }
  std::sort(raw.begin(), raw.end());
  return raw.back() - raw.front() <= 8 ? raw[2] : 0;
}

struct Score {
  int accepted = 0, bad = 0, total = 0, worst = 0;
  void add(int estimate, int reference, bool wrong_target) {
    if (!estimate) return;
    const int error = std::abs(estimate - reference);
    ++accepted;
    bad += wrong_target || error > 10;
    total += error;
    worst = std::max(worst, error);
  }
  void print() const {
    std::printf(" %d/%d/%.2f/%d", accepted, bad, accepted ? double(total) / accepted : 0, worst);
  }
};

static void compare(Scenario s, const char *name) {
  History visible{};
  water_monitor::RadarReportGate gate;
  const bool masked = s <= Scenario::Spikes;
  const float psi = s == Scenario::Quiet || s == Scenario::Draw ? 2 : 30;
  Score direct, bounded;
  int numeric = 0, run = 0, longest = 0, joint = 0, absent = 0, missing = 0;
  int paired = 0, outliers = 0, opportunities = 0;
  double sum = 0, squares = 0, absolute = 0, shifted = 0;
  bool available = false;
  for (int i = 0; i < int(visible.size()); ++i) {
    const auto original = fallback::input(s, i);
    auto &frame = visible[i];
    frame = original.frame;
    const bool in_gap = i >= begin_loss && i < end_loss;
    const bool received = frame.protocol != RadarProtocol::NoData;
    const bool raw = std::isfinite(frame.raw_metres);
    if (masked) {
      assert(raw && std::isfinite(frame.filtered_metres));
      // Use identical pairs for zero lag and raw leading by three frames.
      if (i >= 3) {
        const int diff = mm(frame.raw_metres) - mm(frame.filtered_metres);
        ++paired;
        sum += diff;
        squares += double(diff) * diff;
        absolute += std::abs(diff);
        shifted += std::abs(mm(visible[i - 3].raw_metres) - mm(frame.filtered_metres));
        outliers += std::abs(diff) > 10;
      }
      if (in_gap) frame.filtered_metres = NAN;
    }
    if (in_gap) {
      assert(!std::isfinite(frame.filtered_metres));
      if (!received) ++missing;
      else if (frame.protocol == RadarProtocol::Modbus) ++absent;
      else if (raw) ++numeric;
      else ++joint;
      run = raw ? run + 1 : 0;
      longest = std::max(longest, run);
    }
    if (received) gate.sample(frame.filtered_metres, i * 100, i == 0);
    if (i % 10) continue;
    const auto report = gate.report(psi, i * 100);
    if (report) available = std::isfinite(*report);
    if (i == 50) assert(available);
    if (i >= end_loss) {
      // Stop extrapolating even while filtered confidence rebuilds.
      assert(!guarded(visible, i));
      if (i == 130) assert(available);
      if (s == Scenario::Conflict && available && report) assert(*report < 1);
    }
    if (!in_gap || available) continue;
    ++opportunities;
    const int reference = masked ? mm(original.frame.filtered_metres) : original.truth_mm;
    const bool wrong = s == Scenario::Lost || s == Scenario::Single || s == Scenario::Limit;
    direct.add(raw ? mm(frame.raw_metres) : 0, reference, wrong);
    const int estimate = guarded(visible, i);
    bounded.add(estimate, reference, wrong);
    if (s == Scenario::Lost) assert(bool(estimate) == (i < 90));
    if (s == Scenario::Abrupt && i >= 80) assert(!estimate);
  }
  assert(available && numeric + joint + absent + missing == end_loss - begin_loss);
  std::printf("%-9s %d/%d/%d/%d/%d checks %d", name, numeric, longest, joint, absent, missing,
              opportunities);
  direct.print();
  bounded.print();
  if (paired) {
    const double bias = sum / paired;
    std::printf(" pairs %.2f/%.2f/%.2f/%.2f/%d", bias,
                std::sqrt(squares / paired - bias * bias), absolute / paired,
                shifted / paired, outliers);
  }
  std::puts("");
  assert(opportunities == (s == Scenario::Missing ? 2 : 4));
  if (masked) {
    assert(numeric == 50 && direct.accepted == 4);
    assert(bounded.accepted == (s == Scenario::Abrupt || s == Scenario::Spikes ? 1 : 2));
    assert(!bounded.bad && bounded.worst <= 2);
  }
  if (s == Scenario::Spikes) assert(direct.worst > 39000 && !bounded.bad);
  if (s == Scenario::Lost) assert(bounded.bad == 2 && bounded.worst > 20);
  if (s == Scenario::Single) assert(joint == 49 && direct.bad == 1 && !bounded.accepted);
  if (s == Scenario::Limit) assert(direct.bad == 4 && !bounded.accepted);
  if (s == Scenario::Both) assert(joint == 50 && !direct.accepted);
  if (s == Scenario::Missing) assert(missing == 50 && !direct.accepted);
  if (s == Scenario::Modbus) assert(absent == 5 && !direct.accepted);
  if (s == Scenario::Conflict) assert(bounded.accepted == 2 && !bounded.worst);
}

int main() {
  std::puts("Numeric/run/joint/unsupported/no frame. Direct then guarded: count/bad/MAE/max mm.");
  std::puts("Unmasked pairs: bias/SD/MAE/shifted MAE mm/outliers.");
  compare(Scenario::Quiet, "quiet");
  compare(Scenario::Draw, "draw");
  compare(Scenario::Refill, "refill");
  compare(Scenario::Ripple, "ripple");
  compare(Scenario::Slope, "slope");
  compare(Scenario::Abrupt, "abrupt");
  compare(Scenario::Spikes, "spikes");
  compare(Scenario::Lost, "lost");
  compare(Scenario::Single, "single");
  compare(Scenario::Limit, "limit");
  compare(Scenario::Both, "both");
  compare(Scenario::Missing, "silence");
  compare(Scenario::Modbus, "Modbus");
  compare(Scenario::Conflict, "conflict");
}
