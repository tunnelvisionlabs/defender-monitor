#pragma once

#include <ArduinoJson.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

#include "ld8001h_reader.h"
#include "radar_reporting.h"

namespace water_monitor {

// UART loop only. Record a decoded pair once, then record each reporting
// check separately, even if no bytes arrived. All times are monotonic ms.
// Preserve insertion order because the reader can finish an unterminated
// line after a check, with the earlier timestamp of its last byte.
class RadarTrace {
 public:
  void frame(const bench::RadarObservation &pair, uint32_t at) {
    const auto kind = pair.protocol == bench::RadarProtocol::Ascii ? Kind::Ascii : Kind::Modbus;
    live_.push({at, pair.raw_metres, pair.filtered_metres, kind, false});
  }

  // A disengaged report was suppressed. An engaged NaN published loss.
  void check(uint32_t now, float psi, std::optional<float> report) {
    const auto kind = !std::isfinite(psi) ? Kind::Unknown :
                      radar_high_pressure(psi) ? Kind::High : Kind::Low;
    live_.push({now, psi, report.value_or(NAN), kind, !report});
  }

  // Randomize the first token at boot so an older client's next page
  // is unlikely to match a new boot's snapshot.
  void seed(uint32_t value) { sequence_ = value & INT32_MAX; }

  // Request (0, 0) to replace the frozen copy. Reuse the positive token
  // and zero-based page index to read it without pausing the UART or
  // changing the live reporting gates. The caller owns the JSON document.
  void write(ArduinoJson::JsonObject root, int32_t snapshot, int32_t page, uint32_t now) {
    if (snapshot == 0 && page == 0) {
      frozen_ = live_;
      frozen_at_ = now;
      if (++sequence_ > INT32_MAX) sequence_ = 1;
      token_ = static_cast<int32_t>(sequence_);
    } else if (snapshot <= 0 || snapshot != token_) {
      root["error"] = "Unknown snapshot";
      return;
    }
    const size_t pages = frozen_.size ? (frozen_.size + kPage - 1) / kPage : 1;
    if (page < 0 || static_cast<size_t>(page) >= pages) {
      root["error"] = "Invalid page";
      return;
    }
    const size_t first = static_cast<size_t>(page) * kPage;
    root["snapshot"] = token_;
    root["page"] = page;
    root["pages"] = pages;
    root["first"] = first;
    root["total"] = frozen_.size;
    root["truncated"] = frozen_.truncated;
    root["age_ms"] = now - frozen_at_;
    root["distance_unit"] = "m";
    root["pressure_unit"] = "psi";
    const uint32_t origin = describe(root);
    auto rows = root["events"].to<ArduinoJson::JsonArray>();
    for (size_t i = first; i < frozen_.size && i < first + kPage; ++i) {
      const auto &event = frozen_.at(i);
      auto row = rows.add<ArduinoJson::JsonArray>();
      row.add(event.at - origin);
      switch (event.kind) {
        case Kind::Ascii: row.add("ASCII"); break;
        case Kind::Modbus: row.add("Modbus"); break;
        case Kind::High: row.add("high"); break;
        case Kind::Low: row.add("low"); break;
        case Kind::Unknown: row.add("unknown"); break;
      }
      if (std::isfinite(event.input)) row.add(event.input);
      else row.add(nullptr);
      if (event.held) row.add("held");
      else if (std::isfinite(event.output)) row.add(event.output);
      else row.add(nullptr);
    }
  }

 private:
  // Keep JSON well below the ESPHome 2026.11.2 builder's 5,119-byte limit.
  static constexpr size_t kPage = 48;
  enum class Kind : uint8_t { Ascii, Modbus, High, Low, Unknown };
  struct Event {
    uint32_t at;
    float input, output;  // Raw/filtered metres or pressure/reported metres.
    Kind kind;
    bool held;
  };
  struct History {
    std::array<Event, 720> events{};
    size_t head = 0, size = 0;
    bool truncated = false;

    void push(Event event) {
      events[head] = event;
      head = (head + 1) % events.size();
      if (size < events.size()) ++size;
      else truncated = true;
    }
    const Event &at(size_t i) const {
      return events[(head + events.size() - size + i) % events.size()];
    }
  };

  struct Run {
    uint32_t start = 0, longest = 0;
    bool active = false;

    void observe(uint32_t at, bool invalid, bool gap) {
      if (!active || gap) start = at;
      active = invalid;
      if (invalid && at - start > longest) longest = at - start;
    }
  };

  // Only count evidence inside this snapshot. Silence cannot extend an
  // invalid run. Unknown Modbus raw data is neither valid nor invalid.
  uint32_t describe(ArduinoJson::JsonObject root) const {
    Run raw, filtered, both;
    size_t frames = 0, valid_raw = 0, valid_filtered = 0, paired = 0, absent = 0, gaps = 0;
    uint32_t last = 0, span = 0;
    for (size_t i = 0; i < frozen_.size; ++i) {
      const auto &e = frozen_.at(i);
      if (frozen_at_ - e.at > span) span = frozen_at_ - e.at;
      const bool ascii = e.kind == Kind::Ascii;
      if (!ascii && e.kind != Kind::Modbus) continue;
      const bool gap = frames && e.at - last >= 3000;
      const bool r = std::isfinite(e.input), f = std::isfinite(e.output);
      gaps += gap;
      ++frames;
      valid_raw += r;
      valid_filtered += f;
      paired += r && f;
      absent += !ascii;
      raw.observe(e.at, ascii && !r, gap);
      filtered.observe(e.at, !f, gap);
      both.observe(e.at, ascii && !r && !f, gap);
      last = e.at;
    }
    root["span_ms"] = span;
    root["frames"] = frames;
    root["valid_raw"] = valid_raw;
    root["valid_filtered"] = valid_filtered;
    root["valid_pairs"] = paired;
    root["raw_absent"] = absent;
    root["gaps"] = gaps;
    if (frames) root["last_frame_age_ms"] = frozen_at_ - last;
    else root["last_frame_age_ms"] = nullptr;
    root["max_raw_invalid_ms"] = raw.longest;
    root["max_filtered_invalid_ms"] = filtered.longest;
    root["max_both_invalid_ms"] = both.longest;
    return frozen_at_ - span;
  }

  History live_, frozen_;
  uint32_t frozen_at_ = 0, sequence_ = 0;
  int32_t token_ = 0;
};

inline RadarTrace &radar_trace() {
  static RadarTrace trace;
  return trace;
}

}  // namespace water_monitor
