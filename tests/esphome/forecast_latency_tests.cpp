#include "ld8001h_reader.h"
#include "radar_reporting.h"
#include "reserve_forecast.h"
#include "template_number_fake.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace water_monitor;

// Score the onset of the first 15 consecutive acceptable one-second
// readings. A missing reading breaks the streak even during warm-up.
struct Streak {
  int count = 0, onset = -1;

  void add(int t, bool ok) {
    count = ok ? count + 1 : 0;
    if (onset < 0 && count == 15) onset = t - 14;
  }

  void print(int first_report) const {
    if (onset < 0) std::printf("unsettled");
    else std::printf("%ds from change, %ds from report", onset, onset - first_report);
  }
};

struct Errors {
  double peak = NAN, mean = 0, sum = 0;
  int n = 0;

  void add(int t, double error) {
    if (!std::isfinite(error)) return;
    peak = std::fmax(peak, std::abs(error));
    // Use a fixed tail so even unsettled traces have comparable variation.
    if (t < 40 || t > 70) return;
    const double delta = error - mean;
    mean += delta / ++n;
    sum += delta * (error - mean);
  }

  void print(const char *unit) const {
    std::printf("peak %.4f %s, +40..70 residual SD %.4f %s (%d samples)",
                peak, unit, n ? std::sqrt(sum / n) : NAN, unit, n);
  }
};

struct ClockScore {
  Streak settled;
  Errors percent;
  int missing = 0, false_finite = 0, outside = 0, peak_at = 0;
  double peak_minutes = NAN, target_minutes = NAN;

  bool add(int t, const Forecast &clock, double reference, const char *status) {
    bool ok = !std::strcmp(clock.status, status);
    if (std::isfinite(reference)) {
      const double error = 100 * (clock.minutes / reference - 1);
      if (std::isfinite(error) && (!peak_at || std::abs(error) > percent.peak)) {
        peak_at = t;
        peak_minutes = clock.minutes;
        target_minutes = reference;
      }
      percent.add(t, error);
      if (!std::isfinite(clock.minutes)) ++missing;
      else if (std::abs(error) > 15) ++outside;
      ok = ok && std::abs(error) <= 15;
    } else {
      // No-use refill has no finite target. A blank with an unavailable
      // or uncertain status is not evidence of a balanced household draw.
      if (std::isfinite(clock.minutes)) ++false_finite;
      else if (!ok) ++missing;
      ok = ok && std::isnan(clock.minutes);
    }
    settled.add(t, ok);
    return ok;
  }

  void print(const char *name, int first, bool no_use) const {
    std::printf("  %s: ", name);
    settled.print(first);
    std::printf(", missing %ds, ", missing);
    if (no_use) std::printf("false finite %ds", false_finite);
    else {
      percent.print("%");
      std::printf(", outside band %ds, peak at +%ds (%.3f vs %.3f min)",
                  outside, peak_at, peak_minutes, target_minutes);
    }
    std::puts("");
  }
};

enum class Source { Clean, Radar, Ripple, IdleCorrection };

// Replay the same ASCII decoding, frame tap, 1 Hz decision, and volume
// calibration as the device. One test stream owns the frame tap at a time.
struct Radar {
  bench::Ld8001hReader reader{[](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    radar_report_gate().sample(frame.filtered_metres, at, gap);
  }};
  TankVolume tank;

  Radar() {
    radar_report_gate() = {};
    TemplateNumberFake empty{1500}, scale{2.794f};
    tank.restore(empty, scale);
  }

  void frame(uint32_t now, double t, double gallons, Source source) {
    double mm = 1500 - gallons / 0.11;
    if (source == Source::Ripple) mm += 2 * std::sin(6.283185307179586 * t / 4.7);
    if (source == Source::IdleCorrection && t < -60) mm += 2;
    const int distance = static_cast<int>(std::nearbyint(mm));
    assert(distance >= 150 && distance < 1000);
    char line[40];
    std::snprintf(line, sizeof line, "R=0.%03d F=0.%03d\n", distance, distance);
    for (const char *p = line; *p; ++p) reader.feed(*p, now);
  }

  const TankLevel &report(uint32_t now, bool off) {
    bench::RadarObservation observation;
    assert(reader.take_observation(now, observation));
    assert(observation.protocol == bench::RadarProtocol::Ascii);
    auto &gate = radar_report_gate();
    if (gate.report(off ? 2 : 38, now)) tank.observe_mm(gate.reported_mm(), now, gate.starts_series());
    return tank.level();
  }
};

static int replay(const char *name, Source source, int before, int after) {
  const bool clean = source == Source::Clean, off = source == Source::IdleCorrection;
  const bool no_use = source == Source::Ripple;
  const auto truth = [=](double t) { return 78 - t * (t <= 0 ? before : after) / 60; };
  const int end = clean ? 70 : 120;
  Radar radar;
  TankLevel level;
  ReserveForecast forecast;
  WaterDemand demand;
  ClockScore primary, backup;
  Streak both;
  Errors residual;
  int first = -1, failures = 0, demand_missing = 0;
  for (int t = -150; t <= end; ++t) {
    const uint32_t now = (t + 151) * 1000;
    const double previous = level.available_gallons;
    if (clean) {
      level.observed_at_ms = now;
      level.available_gallons = std::nearbyint(truth(t) / 0.11) * 0.11;
    } else {
      for (int i = 9; i >= 0; --i) {
        const double at = t - i / 10.0;
        radar.frame(now - 100 * i, at, truth(at), source);
      }
      level = radar.report(now, off);
      if (off) {
        // The 2 mm apparent refill starts at -60 s. The following draw
        // must be reported immediately, without another minute of delay.
        if (t >= -60 && t < 0) assert(level.available_gallons == previous);
        if (t == 0) assert(std::abs(level.available_gallons - previous - 0.22) < 0.001);
        if (t == 1) assert(level.available_gallons < previous);
      }
    }
    assert(forecast.poll(demand, now, level, off ? RatePhase::Off : RatePhase::Running,
                         off ? 0 : 1, now, off ? RefillProgress::Clear : RefillProgress::Unverified, 40));
    if (t <= 0) continue;
    if (first < 0 && level.available_gallons != previous) first = t;

    const double v = truth(t), draw = off ? after : after + 3;
    const double a = off ? (v - 40) / 5 + 20 : no_use ? NAN : v / after;
    const double b = no_use ? NAN : v / draw;
    const auto &p = forecast.primary(), &q = forecast.without_refill();
    const bool p_ok = primary.add(t, p, a, off ? "expected_refill" :
                                 no_use ? "no_projected_depletion" : "at_current_discharge");
    const bool q_ok = backup.add(t, q, b, no_use ?
        (demand.result().inferred_gpm == 0 ? "no_projected_depletion" : "approximately_balanced") :
        "depleting");
    if (off && backup.peak_at == t) {
      const auto &rate = demand.rates().result();
      std::printf("Idle draw peak at +%ds uses %s, %.4f gal/min over %.1fs\n",
                  t, rate_method_name(rate.method), rate.gpm, rate.span_s);
    }
    both.add(t, p_ok && q_ok);
    const double measured = demand.result().gpm;
    if (!std::isfinite(measured)) ++demand_missing;
    residual.add(t, (off ? measured : demand.result().inferred_gpm) - draw);
    if (clean && t >= 40 && !(p_ok && q_ok && std::abs(measured - draw) <= 0.15)) {
      if (++failures == 1)
        std::fprintf(stderr, "%s first failure at +%ds: primary %.4f vs %.4f, "
                     "without refill %.4f vs %.4f, demand %.4f vs %.4f\n",
                     name, t, p.minutes, a, q.minutes, b, measured, draw);
    }
  }
  assert(first > 0);
  std::printf("%s (+1..%ds, first changed report +%ds): both ", name, end, first);
  both.print(first);
  std::puts("");
  primary.print("primary", first, no_use);
  backup.print("without refill", first, no_use);
  std::printf("  demand: missing %ds, ", demand_missing);
  residual.print("gal/min");
  if (clean) std::printf(", %d failed clean ticks", failures);
  std::puts("");
  return failures;
}

int main() {
  assert(std::fegetround() == FE_TONEAREST);  // nearbyint rounds exact ties to even.
  int failures = replay("Clean 1 to 4", Source::Clean, 1, 4);
  failures += replay("Clean 4 to 1", Source::Clean, 4, 1);
  replay("Radar 1 to 4", Source::Radar, 1, 4);
  replay("Radar 4 to 1", Source::Radar, 4, 1);
  replay("Radar 1 to -3 with ripple", Source::Ripple, 1, -3);
  replay("Idle correction then draw", Source::IdleCorrection, 0, 5);
  return failures ? 1 : 0;
}
