#include "forecast_node.h"
#include "ld8001h_reader.h"
#include "radar_reporting.h"

using namespace water_monitor;

// The same decoded stream feeds two local calculations. Only one
// subscriber disconnects, so compare their readings at the same uptime.
struct RadarReplay {
  ForecastNode online, intermittent;
  bench::Ld8001hReader reader{[](const bench::RadarObservation &frame, uint32_t at, bool gap) {
    radar_report_gate().sample(frame.filtered_metres, at, gap);
  }};

  RadarReplay() { radar_report_gate() = {}; }

  void second(int mm, float psi, bool stray = false) {
    auto &gate = radar_report_gate();
    for (int i = 1; i <= 20; ++i) {
      const uint32_t at = online.now + 50;
      if (i % 2 == 0) {
        char line[40];
        std::snprintf(line, sizeof line, "R=0.790 F=0.%03d\n", stray && i == 20 ? 900 : mm);
        for (const char *p = line; *p; ++p) reader.feed(*p, at);
      }
      std::optional<float> distance;
      if (i == 20) {
        bench::RadarObservation obs;
        assert(reader.take_observation(at, obs) && obs.raw_metres == 0.790f);
        assert(std::isfinite(obs.filtered_metres) == (mm != 0 || stray));
        distance = gate.report(online.pressure.latest_psi(at), at);
      }
      const bool baseline = distance && gate.starts_series();
      online.step(psi, distance, baseline);
      intermittent.step(psi, distance, baseline);
    }
  }

  void expect(const char *primary, double minutes, const char *backup, double without) const {
    assert(online.now == intermittent.now);
    online.client.expect(primary, minutes, backup, without);
    intermittent.outputs.expect(primary, minutes, backup, without);
    if (intermittent.connected) intermittent.client.expect(primary, minutes, backup, without);
  }
};

static void reconnect_cannot_revive_a_draw_across_filtered_radar_loss(int duration, bool start) {
  RadarReplay replay;
  auto &node = replay.intermittent;
  const auto &rate = node.demand.rates().result();
  // 16 mm per 11 seconds gives a 9.6 gal/min household draw. The last
  // supported distance is 824 mm (74.36 gal).
  for (int s = 0; s <= 33; ++s) replay.second(776 + 16 * (s / 11), 2);
  replay.expect("expected_refill", 9.63977, "depleting", 7.74583);
  const double before = node.level.available_gallons;
  node.disconnect();
  replay.second(0, start ? 38 : 2);
  assert(rate.age_s == 1);  // One bad second still leaves two thirds of the frames valid.
  if (start) replay.expect("at_current_discharge", 7.74583, "demand_uncertain", NAN);
  else replay.expect("expected_refill", 9.63977, "depleting", 7.74583);

  // Support drops on the second bad check and returns on the second
  // healthy one. A plausible raw distance and one stray good frame remain.
  const auto loss_at = node.now + 1000;
  for (int s = 2; s <= duration + 1; ++s) {
    const float psi = !start ? 2 : s <= 5 ? 38 : s == 6 ? 28 : 40;
    replay.second(s > duration ? 824 : 0, psi, s == 8);
    assert(!node.level.observed_at_ms && rate.evidence == RateEvidence::SourceUnavailable);
    if (s == 8) node.connect();
    replay.expect("source_unavailable", NAN, "source_unavailable", NAN);
  }

  node.disconnect();
  replay.second(824, start ? 40 : 2);
  node.connect();
  assert(node.now - loss_at == duration * 1000u);
  assert(node.level.available_gallons == before && !node.level.moved_at_ms);
  assert(rate.evidence == RateEvidence::Collecting);
  replay.expect("establishing_estimate", NAN, "establishing_estimate", NAN);

  // A running Defender now offsets 3 gal/min of the same draw. Net loss
  // is 1 mm/s. The three-second average and blend lag the ramp by 2 mm.
  const int span = start ? 21 : 22;
  node.disconnect();
  for (int s = 1; s <= span; ++s) {
    replay.second(start ? 824 + s : 824 + 16 * (s / 11), start ? 40 : 2);
    if (s < span) replay.expect("establishing_estimate", NAN, "establishing_estimate", NAN);
  }
  node.connect();
  assert(rate.span_s == span && rate.age_s == 0 && rate.evidence == RateEvidence::CurrentPhase);
  if (start) replay.expect("at_current_discharge", 10.95, "depleting", 7.528125);
  else replay.expect("expected_refill", 9.27311, "depleting", 7.37917);
}

int main() {
  for (int duration : {16, 18, 33}) {
    reconnect_cannot_revive_a_draw_across_filtered_radar_loss(duration, false);
    reconnect_cannot_revive_a_draw_across_filtered_radar_loss(duration, true);
  }
  std::puts("Forecast radar gap scenarios passed");
}
