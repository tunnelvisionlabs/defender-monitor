#include "ld8001h_reader.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>

using bench::Ld8001hReader;
using bench::RadarObservation;
using bench::RadarProtocol;

static void feed_string(Ld8001hReader &reader, const char *text, uint32_t now) {
  for (; *text; ++text) {
    reader.feed(static_cast<uint8_t>(*text), now);
  }
}

static bool near(float actual, float expected) {
  return std::fabs(actual - expected) < 0.0001f;
}

static void ascii_stream_stays_passive_and_expires() {
  Ld8001hReader reader;
  RadarObservation out;
  assert(!reader.poll_due(0));
  assert(reader.take_observation(0, out));
  assert(out.protocol == RadarProtocol::Waiting && std::isnan(out.filtered_metres));
  feed_string(reader, "R=001.937 F=001.936\r\n", 100);
  assert(!reader.poll_due(2000));
  assert(reader.take_observation(2000, out));
  assert(out.protocol == RadarProtocol::Ascii);
  assert(near(out.raw_metres, 1.937f) && near(out.filtered_metres, 1.936f));
  assert(!reader.take_observation(2001, out));
  assert(reader.poll_due(3100));
  assert(reader.take_observation(3100, out));
  assert(out.protocol == RadarProtocol::NoData && std::isnan(out.filtered_metres));
}

static void ascii_idle_frame_supports_duplicate_r_and_bounds() {
  Ld8001hReader reader;
  RadarObservation out;
  assert(!reader.poll_due(0));
  feed_string(reader, "R=000.300 R=000.299", 100);
  assert(!reader.poll_due(125));
  assert(reader.take_observation(125, out));
  assert(out.protocol == RadarProtocol::Ascii);
  assert(near(out.raw_metres, 0.300f) && near(out.filtered_metres, 0.299f));
  feed_string(reader, "R=000.000 F=040.001\n", 1100);
  assert(reader.take_observation(1125, out));
  assert(out.protocol == RadarProtocol::Ascii);
  assert(std::isnan(out.raw_metres) && std::isnan(out.filtered_metres));
}

static void modbus_requires_a_complete_checked_read_reply() {
  Ld8001hReader reader;
  RadarObservation out;
  assert(!reader.poll_due(0));
  assert(!reader.poll_due(1999));
  assert(reader.poll_due(2000));
  assert(!reader.poll_due(2001));
  // Fictional 1000 mm register value with a known Modbus CRC.
  const uint8_t reply[] = {0x01, 0x03, 0x02, 0x03, 0xE8, 0xB8, 0xFA};
  for (auto byte : reply) reader.feed(byte, 2020);
  assert(reader.take_observation(2020, out));
  assert(out.protocol == RadarProtocol::Modbus && near(out.filtered_metres, 1.0f));
  assert(std::isnan(out.raw_metres));
  assert(reader.poll_due(3000));
  for (std::size_t i = 0; i < sizeof(reply); ++i) {
    reader.feed(i == 6 ? 0 : reply[i], 3020);
  }
  assert(!reader.poll_due(3300));
  assert(reader.take_observation(5020, out));
  assert(out.protocol == RadarProtocol::NoData && std::isnan(out.filtered_metres));
}

static void malformed_or_overlong_ascii_cannot_create_a_reading() {
  Ld8001hReader reader;
  RadarObservation out;
  assert(!reader.poll_due(0));
  for (int i = 0; i < 70; ++i) reader.feed('X', 100);
  feed_string(reader, "R=1.0 F=2.0\n", 100);
  feed_string(reader, "R=1.0 F=\n", 200);
  assert(reader.take_observation(200, out));
  assert(out.protocol == RadarProtocol::Waiting && std::isnan(out.filtered_metres));
}

int main() {
  ascii_stream_stays_passive_and_expires();
  ascii_idle_frame_supports_duplicate_r_and_bounds();
  modbus_requires_a_complete_checked_read_reply();
  malformed_or_overlong_ascii_cannot_create_a_reading();
  std::puts("LD8001H reader: 4 scenarios passed.");
}
