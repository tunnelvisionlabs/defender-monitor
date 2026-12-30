#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace bench {

// LD8001H variants either stream R/F distances (metres) or answer a
// read-only Modbus register 1 request (filtered distance in millimetres).
inline constexpr std::array<uint8_t, 8> kReadDistanceRequest{
    0x01, 0x03, 0x00, 0x01, 0x00, 0x01, 0xD5, 0xCA};

enum class RadarProtocol { Waiting, Ascii, Modbus, NoData };

inline const char *protocol_name(RadarProtocol protocol) {
  switch (protocol) {
    case RadarProtocol::Ascii: return "ASCII";
    case RadarProtocol::Modbus: return "Modbus";
    case RadarProtocol::NoData: return "No recent data";
    case RadarProtocol::Waiting: return "Waiting for data";
  }
  return "Unknown";
}

struct RadarObservation {
  RadarProtocol protocol = RadarProtocol::Waiting;
  float raw_metres = NAN;
  float filtered_metres = NAN;
};

class Ld8001hReader {
 public:
  // Optional synchronous tap on the caller's loop. One callback per decoded
  // frame, including invalid distances (NaN), never for a cached observation.
  // Borrow both fields for the duration of the callback. The timestamp is
  // the last byte's monotonic arrival time in ms. The flag marks boot or
  // the first frame after the preceding frame went stale.
  using FrameCallback = void (*)(const RadarObservation &, uint32_t, bool);
  explicit Ld8001hReader(FrameCallback on_sample = nullptr) : on_sample_(on_sample) {}

  void feed(uint8_t byte, uint32_t now) {
    start(now);
    // Finish a previous ASCII report if its sender omitted line endings.
    if (now - last_byte_at_ >= kLineIdleMs) {
      finish_line(last_byte_at_);
    }
    last_byte_at_ = now;

    if (waiting_for_reply_ && now - last_request_at_ < kReplyTimeoutMs) {
      feed_modbus(byte, now);
    }

    if (byte == '\r' || byte == '\n') {
      finish_line(now);
    } else if ((byte >= ' ' && byte <= '~') || byte == '\t') {
      if (line_length_ < sizeof(line_) - 1 && !line_overflow_) {
        line_[line_length_++] = static_cast<char>(byte);
      } else {
        line_overflow_ = true;
      }
    } else {
      line_length_ = 0;
      line_overflow_ = false;
    }
  }

  // Only issue the documented read request when no streaming data is present.
  // The caller sends kReadDistanceRequest if this returns true.
  bool poll_due(uint32_t now) {
    start(now);
    if (now - last_byte_at_ >= kLineIdleMs) {
      finish_line(last_byte_at_);
    }
    if (waiting_for_reply_ && now - last_request_at_ >= kReplyTimeoutMs) {
      waiting_for_reply_ = false;
      modbus_length_ = 0;
    }
    if (waiting_for_reply_ || now - started_at_ < kListenFirstMs ||
        now - last_byte_at_ < kPollIdleMs || now - last_request_at_ < kPollIntervalMs) {
      return false;
    }
    if (have_sample_ && latest_.protocol == RadarProtocol::Ascii &&
        now - sample_at_ < kStaleMs) {
      return false;
    }
    waiting_for_reply_ = true;
    modbus_length_ = 0;
    last_request_at_ = now;
    return true;
  }

  // Publish at most once per second. Missing/stale data becomes unavailable;
  // a structurally valid Modbus response never invents a raw distance.
  bool take_observation(uint32_t now, RadarObservation &out) {
    start(now);
    if (published_ && now - last_publish_at_ < kPublishIntervalMs) {
      return false;
    }
    published_ = true;
    last_publish_at_ = now;
    if (have_sample_ && now - sample_at_ < kStaleMs) {
      out = latest_;
    } else {
      out = RadarObservation{};
      if (now - started_at_ >= kStaleMs) {
        out.protocol = RadarProtocol::NoData;
      }
    }
    return true;
  }

 private:
  static constexpr uint32_t kLineIdleMs = 25;
  static constexpr uint32_t kListenFirstMs = 2000;
  static constexpr uint32_t kPollIdleMs = 200;
  static constexpr uint32_t kReplyTimeoutMs = 300;
  static constexpr uint32_t kPollIntervalMs = 1000;
  static constexpr uint32_t kPublishIntervalMs = 1000;
  static constexpr uint32_t kStaleMs = 3000;

  void start(uint32_t now) {
    if (!started_) {
      started_ = true;
      started_at_ = last_byte_at_ = last_request_at_ = now;
    }
  }

  static float valid_distance(float value) {
    return std::isfinite(value) && value >= 0.15f && value <= 40.0f ? value : NAN;
  }

  void accept(RadarProtocol protocol, float raw, float filtered, uint32_t now) {
    latest_ = {protocol, valid_distance(raw), valid_distance(filtered)};
    if (on_sample_) {
      on_sample_(latest_, now, !have_sample_ || now - sample_at_ >= kStaleMs);
    }
    have_sample_ = true;
    sample_at_ = now;
    waiting_for_reply_ = false;
    modbus_length_ = 0;
  }

  static const char *skip_spaces(const char *p) {
    while (*p == ' ' || *p == '\t') {
      ++p;
    }
    return p;
  }

  void finish_line(uint32_t now) {
    if (line_length_ == 0 && !line_overflow_) {
      return;
    }
    line_[line_length_] = '\0';
    const bool complete = !line_overflow_;
    line_length_ = 0;
    line_overflow_ = false;
    if (!complete) {
      return;
    }
    const char *p = skip_spaces(line_);
    if (p[0] != 'R' || p[1] != '=') {
      return;
    }
    p += 2;
    char *end = nullptr;
    const float raw = std::strtof(p, &end);
    if (end == p || (*end != ' ' && *end != '\t')) {
      return;
    }
    p = skip_spaces(end);
    // Some firmware reports both fields as R; the second is filtered.
    if ((p[0] != 'F' && p[0] != 'R') || p[1] != '=') {
      return;
    }
    p += 2;
    const float filtered = std::strtof(p, &end);
    if (end == p || *skip_spaces(end) != '\0') {
      return;
    }
    accept(RadarProtocol::Ascii, raw, filtered, now);
  }

  static uint16_t modbus_crc(const uint8_t *data, std::size_t count) {
    uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < count; ++i) {
      crc ^= data[i];
      for (unsigned bit = 0; bit < 8; ++bit) {
        crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
      }
    }
    return crc;
  }

  void feed_modbus(uint8_t byte, uint32_t now) {
    if ((modbus_length_ == 0 && byte != 0x01) ||
        (modbus_length_ == 1 && byte != 0x03) ||
        (modbus_length_ == 2 && byte != 0x02)) {
      modbus_length_ = 0;
      if (byte == 0x01) {
        modbus_[modbus_length_++] = byte;
      }
      return;
    }
    modbus_[modbus_length_++] = byte;
    if (modbus_length_ != sizeof(modbus_)) {
      return;
    }
    modbus_length_ = 0;
    const uint16_t crc = modbus_crc(modbus_, 5);
    if (modbus_[5] != (crc & 0xFF) || modbus_[6] != (crc >> 8)) {
      return;
    }
    const uint16_t millimetres = (static_cast<uint16_t>(modbus_[3]) << 8) | modbus_[4];
    accept(RadarProtocol::Modbus, NAN, millimetres / 1000.0f, now);
  }

  FrameCallback on_sample_;
  bool started_ = false;
  bool have_sample_ = false;
  bool published_ = false;
  bool waiting_for_reply_ = false;
  uint32_t started_at_ = 0;
  uint32_t last_byte_at_ = 0;
  uint32_t last_request_at_ = 0;
  uint32_t sample_at_ = 0;
  uint32_t last_publish_at_ = 0;
  RadarObservation latest_;
  char line_[64] = {};
  std::size_t line_length_ = 0;
  bool line_overflow_ = false;
  uint8_t modbus_[7] = {};
  std::size_t modbus_length_ = 0;
};

}  // namespace bench
