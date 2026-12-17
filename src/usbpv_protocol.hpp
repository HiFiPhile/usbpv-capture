#pragma once

#include "usbpv_lib.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace usbpv {
// Additional native callback types in the vendor status type nibble.
constexpr int kIoEvent = 5;
constexpr int kBusEvent = 6;
constexpr int kDroppedEvent = 7;

inline int packet_speed(unsigned speed) {
  constexpr int speeds[] = {UPV_SPD_HIGH, UPV_SPD_FULL, UPV_SPD_LOW, UPV_SPD_Unknown};
  return speeds[speed & 3];
}

// V3 auto detection starts on the high-speed PHY. An already active HS
// bus produces packets immediately, with no speed-change event.
inline int initial_packet_speed(UPV_CaptureSpeed speed) {
  return speed == UPV_Cap_Speed_Auto ? UPV_SPD_HIGH : packet_speed(speed);
}

inline std::uint32_t little24(const std::uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16);
}
inline std::uint64_t little56(const std::uint8_t* p) {
  return little24(p) | (std::uint64_t(little24(p + 3)) << 24) | (std::uint64_t(p[6]) << 48);
}

// A complete transaction is validated before any of its packets are emitted.
// The callback consumes borrowed data before the reader reuses the buffer.
class ProtocolParser {
 public:
  ProtocolParser(void* context, pfn_packet_handler callback, UPV_CaptureSpeed speed)
      : context_(context), callback_(callback), speed_(initial_packet_speed(speed)) {}
  bool feed(const std::uint8_t* data, std::size_t size, std::uint64_t host_ns);
  bool started() const { return started_; }
  bool finish();
  const std::string& error() const { return error_; }

 private:
  static constexpr std::size_t max_packet = 1050;
  static constexpr std::size_t max_group = 12 + 7 * (6 + max_packet);
  bool fail(const char* error);
  std::size_t record_size(const std::uint8_t* record);
  bool decode(const std::uint8_t* record, std::size_t size, std::uint64_t host_ns);
  void timestamp(std::uint64_t ticks, bool full, std::uint64_t host_ns);
  void emit(const std::uint8_t* data, std::size_t size, int status) const;
  void* context_;
  pfn_packet_handler callback_;
  int speed_;
  std::array<std::uint8_t, max_group> record_{};
  std::size_t used_ = 0;
  bool started_ = false, have_time_ = false;
  std::uint64_t epoch_ns_ = 0, last_ns_ = 0, ticks_ = 0, first_ticks_ = 0;
  std::string error_;
};
}  // namespace usbpv
