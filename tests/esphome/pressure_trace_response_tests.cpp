// Add the ESPHome build's managed_components/bblanchon__arduinojson/src
// to the host include path to exercise the same serializer as the ESP32.
#include "pressure_replay.h"
#include "pressure_trace_response.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <cstring>

using water_monitor::PressureStartup;
using water_monitor::write_pressure_trace;

static void retry_keeps_first_trace_readable_including_missing_values() {
  PressureStartup c;
  ArduinoJson::JsonDocument response;
  auto read_previous = [&] {
    write_pressure_trace(response.to<ArduinoJson::JsonObject>(), c.previous_trace());
  };
  auto read_latest = [&] {
    write_pressure_trace(response.to<ArduinoJson::JsonObject>(), c.trace(), c.active());
  };
  read_previous();
  assert(response.size() == 2 && response["number"] == 0 && response["status"] == "Waiting");
  for (uint32_t t = 0; t < 3000; t += 50) c.record(2, t);
  for (uint32_t t = 3000; t < 18000; t += 50) c.record(t == 3050 ? NAN : 30.125f, t);
  for (uint32_t t = 18000; t < 25000; t += 50) c.record(8, t);
  read_latest();
  assert(response["number"] == 1 && response["status"] == "Incomplete");
  assert(response["count"] == 340 && response["psi"].size() == 340);
  assert(response["offset_ms"].size() == 340 && response["offset_ms"][0] == -2000);
  assert(response["offset_ms"][40] == 0 && response["offset_ms"][339] == 14950);
  assert(std::fabs(response["psi"][40].as<float>() - 30.13f) < 0.001f);
  assert(response["psi"][41].isNull());
  char first[8192], previous[8192];
  assert(ArduinoJson::serializeJson(response, first, sizeof first) < sizeof first);

  c.record(32, 25000);
  read_latest();
  assert(response.size() == 2 && response["number"] == 2 && response["status"] == "Recording");
  read_previous();
  assert(ArduinoJson::serializeJson(response, previous, sizeof previous) < sizeof previous);
  assert(std::strcmp(first, previous) == 0);

  for (uint32_t t = 25050; t <= 40000; t += 50) c.record(38, t);
  read_latest();
  assert(response["number"] == 2 && response["status"] == "Complete");
  assert(response["count"] == 340 && response["psi"][0] == 8 && response["psi"][40] == 32);
  read_previous();
  assert(ArduinoJson::serializeJson(response, previous, sizeof previous) < sizeof previous);
  assert(std::strcmp(first, previous) == 0);
}

static void shutdown_response_retains_attempt_and_measured_offsets_across_a_retry() {
  Replay r;
  ArduinoJson::JsonDocument response;
  const auto &capture = r.loop.shutdown();
  auto read = [&] {
    write_pressure_trace(response.to<ArduinoJson::JsonObject>(), capture.trace(), capture.active());
  };
  r.run();
  read();
  assert(response.size() == 2 && response["status"] == "Waiting");
  r.sample(60);
  read();
  assert(response.size() == 2 && response["number"] == 1 && response["status"] == "Recording");
  r.sample(NAN);
  r.next += 200;
  r.through(35050, 25);
  r.retry();
  read();
  assert(response["number"] == 1 && response["status"] == "Incomplete");
  assert(response["count"] == 437 && response["offset_ms"].size() == 437);
  assert(response["offset_ms"][0] == -2000 && response["offset_ms"][40] == 0);
  assert(response["psi"][40] == 60 && response["psi"][41].isNull());
  assert(response["offset_ms"][42] == 300 && response["offset_ms"][436] == 20000);
  r.run();
  r.sample(55);
  r.through(35050, 20);
  read();
  assert(response["number"] == 2 && response["status"] == "Complete");
  assert(response["count"] == 441 && response["psi"].size() == 441);
  assert(response["psi"][40] == 55 && response["offset_ms"][440] == 20000);
}

int main() {
  retry_keeps_first_trace_readable_including_missing_values();
  shutdown_response_retains_attempt_and_measured_offsets_across_a_retry();
  std::puts("Pressure trace responses passed");
}
