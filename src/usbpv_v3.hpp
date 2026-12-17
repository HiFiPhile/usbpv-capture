#pragma once
#include "usbpv_native.hpp"
#include <chrono>
#include <cstddef>

namespace usbpv::native {
// Both transports share the MCU control protocol. The bulk IN pipe is
// dedicated to the capture stream, including during start and stop.
class V3Controller {
 protected:
  using Byte = std::uint8_t;
  virtual void control(Byte type, Byte request, std::uint16_t value,
                       std::uint16_t index, Byte* data, std::uint16_t length) = 0;
  virtual void write_image(const Byte* data, int length) = 0;
  virtual void flush_input() = 0;
  ~V3Controller() = default;

 public:
  void configure(const CaptureOptions& options);
  void start();
  void begin_stop();
  void check_stop_deadline();
  void stop_capture();
  void stop_fifo();
  bool drained(std::uint32_t received);

 private:
  void command(Byte request, std::uint16_t value = 0, std::uint16_t index = 0);
  void write_window(Byte address, Byte value);
  void read_registers(Byte address, Byte* result, unsigned count, bool increment);
  Byte read_window(Byte address);
  void check_identity();
  void set_filters(const CaptureOptions& options);
  bool automatic_ = false;
  Byte filter_mode_ = 1;
  bool stopped_ = false;
  std::chrono::steady_clock::time_point stop_started_{};
};
}  // namespace usbpv::native
