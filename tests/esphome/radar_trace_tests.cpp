#include "radar_reporting.h"
#include "radar_trace.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>

using water_monitor::RadarTrace;
using bench::RadarProtocol;
using bench::RadarObservation;

static ArduinoJson::JsonDocument read(RadarTrace &trace, uint32_t now,
                                      int32_t id = 0, int32_t page = 0) {
  ArduinoJson::JsonDocument response;
  trace.write(response.to<ArduinoJson::JsonObject>(), id, page, now);
  assert(!response.overflowed() && ArduinoJson::measureJson(response) < 4096);
  return response;
}

static void decoded_pairs_stay_aligned_with_checks_across_millis_wrap() {
  static RadarTrace trace;
  static water_monitor::RadarReportGate gate;
  static water_monitor::RadarFrameRate rate;
  bench::Ld8001hReader reader([](const RadarObservation &frame, uint32_t at, bool gap) {
    trace.frame(frame, at);
    rate.frame(frame.filtered_metres);
    gate.sample(frame.filtered_metres, at, gap);
  });
  const uint32_t start = UINT32_MAX - 250;
  auto feed = [&](uint32_t ms, const char *text) {
    while (*text) reader.feed(*text++, start + ms);
  };
  auto check = [&](uint32_t ms, float psi) {
    RadarObservation obs;
    const uint32_t now = start + ms;
    assert(reader.take_observation(now, obs));
    trace.check(now, psi, gate.report(psi, now));
  };
  rate.tick(start);
  feed(0, "R=1.125 F=0.875\r\nR=1.125 R=0.875\n");
  check(0, 20);
  check(1000, 21);  // A cached observation changes mode without another frame.
  feed(2000, "R=0 F=0.875");
  check(2000, NAN);
  // Finalizing the unterminated line keeps the last byte's timestamp but
  // must not make that frame available retroactively to the prior check.
  assert(!reader.poll_due(start + 2025));
  feed(2100, "R=0 F=0\n");
  feed(2200, "R=0 R=41\n");
  feed(2300, "R=1 F=0\n");
  check(3000, 2);
  feed(5300, "R=0 F=0\n");  // Exactly three seconds of silence breaks the run.
  feed(5400, "R=0 F=0\n");
  rate.tick(start + 10000);
  const auto d = read(trace, start + 10000);
  assert(d["distance_unit"] == "m" && d["pressure_unit"] == "psi");
  assert(d["truncated"] == false && d["span_ms"] == 10000);
  assert(d["frames"] == 8 && d["valid_raw"] == 3 && d["valid_filtered"] == 3);
  assert(d["valid_pairs"] == 2 && d["raw_absent"] == 0 && d["gaps"] == 1);
  assert(d["max_raw_invalid_ms"] == 200 && d["max_filtered_invalid_ms"] == 200);
  assert(d["max_both_invalid_ms"] == 100 && d["last_frame_age_ms"] == 4600);
  assert(rate.last().frames == 8 && rate.last().valid == 3);
  const auto events = d["events"];
  assert(events.size() == 12 && events[0][1] == "ASCII" && events[1][0] == 0);
  assert(events[0][2] == 1.125f && events[1][3] == 0.875f);
  // Both initial frames were drained at once. The pair cannot establish
  // availability without an observation at another time.
  assert(events[2][1] == "low" && events[2][2] == 20 && events[2][3].isNull());
  assert(events[3][0] == 1000 && events[3][1] == "high" && events[3][3] == "held");
  assert(events[4][1] == "unknown" && events[4][2].isNull() && events[4][3] == "held");
  assert(events[5][0] == 2000 && events[5][2].isNull() && events[5][3] == 0.875f);
  assert(events[6][2].isNull() && events[6][3].isNull());
  assert(events[8][2] == 1 && events[8][3].isNull() && events[9][3] == "held");
}

static void modbus_has_no_raw_measurement_or_raw_invalid_run() {
  static RadarTrace trace;
  bench::Ld8001hReader reader([](const RadarObservation &frame, uint32_t at, bool) {
    trace.frame(frame, at);
  });
  assert(!reader.poll_due(0));
  const uint8_t reply[] = {0x01, 0x03, 0x02, 0x03, 0xE8, 0xB8, 0xFA};
  for (uint32_t t : {2000, 3000}) {
    assert(reader.poll_due(t));
    for (auto byte : reply) reader.feed(byte, t + 20);
  }
  const auto d = read(trace, 3120);
  assert(d["frames"] == 2 && d["raw_absent"] == 2 && d["valid_filtered"] == 2);
  assert(d["valid_pairs"] == 0 && d["valid_raw"] == 0 && d["max_raw_invalid_ms"] == 0);
  const auto row = d["events"][1];
  assert(row[0] == 1000 && row[1] == "Modbus" && row[2].isNull() && row[3] == 1);
}

static void pages_keep_one_snapshot_even_after_the_live_ring_turns_over() {
  RadarTrace trace;
  // 660 frames at 10 Hz plus 66 checks. The retained history starts at
  // 500 ms, partway into a raw-invalid run which ends at 1000 ms.
  for (uint32_t i = 0; i < 660; ++i) {
    trace.frame({RadarProtocol::Ascii, i <= 10 ? NAN : 0.812f, 0.811f}, i * 100);
    if (i % 10 == 0) trace.check(i * 100, 30, std::nullopt);
  }
  const auto first = read(trace, 66000);
  const int32_t id = first["snapshot"];
  assert(id > 0 && first["total"] == 720 && first["pages"] == 15 && first["truncated"] == true);
  assert(first["span_ms"] == 65500 && first["frames"] == 655 && first["max_raw_invalid_ms"] == 500);
  assert(first["events"][0][0] == 0 && first["events"][0][2].isNull());
  for (uint32_t i = 0; i < 730; ++i) {
    trace.frame({RadarProtocol::Ascii, 2, 2}, 66000 + i * 100);
  }
  size_t largest = 0;
  for (int page = 0; page < 15; ++page) {
    const auto d = read(trace, 140000, id, page);
    assert(d["snapshot"] == id && d["page"] == page && d["first"] == page * 48);
    assert(d["events"].size() == 48 && d["age_ms"] == 74000 && d["last_frame_age_ms"] == 100);
    if (page == 14) assert(d["events"][47][0] == 65400 && d["events"][47][1] == "ASCII");
    const auto bytes = ArduinoJson::measureJson(d);
    if (bytes > largest) largest = bytes;
  }
  std::printf("RadarTrace %zu bytes, largest 10 Hz page %zu bytes\n", sizeof(trace), largest);
  assert(!read(trace, 140000, id, 15)["error"].isNull());
  assert(!read(trace, 140000, id, -1)["error"].isNull());
  assert(read(trace, 140000)["snapshot"] != id);
  assert(!read(trace, 140000, id, 1)["error"].isNull());
}

static void silence_and_long_values_fit_bounded_responses() {
  RadarTrace trace;
  trace.seed(INT32_MAX - 2);
  trace.check(0, NAN, NAN);
  const auto d = read(trace, 5000);
  assert(d["frames"] == 0 && d["last_frame_age_ms"].isNull());
  assert(d["events"][0][2].isNull() && d["events"][0][3].isNull());
  for (uint32_t i = 1; i < 96; ++i) {
    trace.check(1234567890 + i * 1000, 98.76543f, 39.12345f);
  }
  const int32_t id = read(trace, 1234667890)["snapshot"];
  const auto page = read(trace, 2234667890U, id, 1);
  assert(page["events"].size() == 48 && page["events"][0][0] == 1234615890);
  assert(read(trace, 2234667890U)["snapshot"] > 0);
  std::printf("Long-value check page %zu bytes\n", ArduinoJson::measureJson(page));
}

int main() {
  decoded_pairs_stay_aligned_with_checks_across_millis_wrap();
  modbus_has_no_raw_measurement_or_raw_invalid_run();
  pages_keep_one_snapshot_even_after_the_live_ring_turns_over();
  silence_and_long_values_fit_bounded_responses();
  std::puts("Radar trace scenarios passed");
}
