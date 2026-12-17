#include "usbpv_v3.hpp"
#include "usbpv_protocol.hpp"
#include "usbpv_fpga.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace usbpv::native {
namespace {
constexpr std::uint8_t kBatch = 0x7c;
constexpr std::uint8_t kCapture = 0xe2;
constexpr std::uint8_t kStatus = 0xe3;
constexpr std::uint8_t kFilter = 0xe6;
constexpr std::uint8_t kIoEnable = 0xed;
}

void V3Controller::command(Byte request, std::uint16_t value, std::uint16_t index) {
  control(0x40, request, value, index, nullptr, 0);
}

void V3Controller::write_window(Byte address, Byte value) {
  Byte data[] = {8, address, 9, value};
  control(0x40, kBatch, 0, 0, data, sizeof(data));
}

void V3Controller::read_registers(Byte address, Byte* result, unsigned count, bool increment) {
  Byte data[20]{};
  if (count > sizeof(data) / 2) throw std::logic_error("oversized register batch");
  auto reg = [&](unsigned i) { return static_cast<Byte>(0x80 | (address + (increment ? i : 0))); };
  for (unsigned i = 0; i < count; ++i) data[2 * i] = reg(i);
  const auto size = static_cast<std::uint16_t>(2 * count);
  control(0x40, kBatch, 1, 0, data, size);
  control(0xc0, kBatch, 0, 0, data, size);
  for (unsigned i = 0; i < count; ++i) {
    if (data[2 * i] != reg(i)) throw std::runtime_error("v3 register address echo mismatch");
    result[i] = data[2 * i + 1];
  }
}

V3Controller::Byte V3Controller::read_window(Byte address) {
  Byte select[] = {8, address};
  control(0x40, kBatch, 0, 0, select, sizeof(select));
  Byte value;
  read_registers(9, &value, 1, false);
  return value;
}

void V3Controller::check_identity() {
  Byte board, magic;
  read_registers(0, &board, 1, false);
  read_registers(0x7f, &magic, 1, false);
  if (board != 0x55 || magic != 0xa5) throw std::runtime_error("invalid v3 board identity");
  for (Byte address : {Byte{0}, Byte{0xe0}}) {
    Byte select[] = {10, 1, 8, address};  // auto-increment the window address
    control(0x40, kBatch, 0, 0, select, sizeof(select));
    Byte id[4];
    read_registers(9, id, 4, false);
    if (address == 0 ? (id[0] != 0x5a || id[1] != 0xa5 || id[2] != 2)
                     : (id[0] != 0x43 || id[1] != 2))
      throw std::runtime_error("unexpected USBPV v3 capture image identity");
  }
}

void V3Controller::set_filters(const CaptureOptions& options) {
  // Global gates apply even when no address/endpoint conditions are selected.
  write_window(0x30, options.flags & UPV_FLAG_SOF ? 0xff : 0xef);
  write_window(0x31, options.flags & UPV_FLAG_NAK ? 0x7f : 0x7d);
  write_window(0x32, 3);
  for (Byte i = 0; i < 8; ++i) {
    unsigned word = 0;
    if (i < options.filters.size()) {
      const auto& pair = options.filters[i];
      word = 1u << 19;
      if (pair.address != UPV_NO_ADDR) word |= (1u << 16) | pair.address;
      if (pair.endpoint != UPV_NO_EP) word |= (1u << 17) | (pair.endpoint << 7);
    }
    Byte data[] = {8, 0xe7, 9, i, 8, 0xe8, 9, static_cast<Byte>(word),
                   8, 0xe9, 9, static_cast<Byte>(word >> 8),
                   8, 0xea, 9, static_cast<Byte>(word >> 16), 8, 0xeb, 9, 0};
    control(0x40, kBatch, 0, 0, data, sizeof(data));
  }
  filter_mode_ = options.accept && !options.filters.empty() ? 3 : 1;
  write_window(kFilter, filter_mode_);
  write_window(kFilter, filter_mode_ | 4);
  if (read_window(kFilter) != filter_mode_) throw std::runtime_error("v3 filter did not apply");
}

void V3Controller::configure(const CaptureOptions& options) {
  using namespace std::chrono_literals;
  if (options.io_mask > 3 || options.filters.size() > 8 || options.speed > UPV_Cap_Speed_Auto ||
      (options.fs_pre && options.speed != UPV_Cap_Speed_Low))
    throw std::runtime_error("invalid v3 capture options");
  automatic_ = options.speed == UPV_Cap_Speed_Auto;
  std::array<Byte, 4> version{};
  control(0xc0, 0x75, 0, 1, version.data(), 4);
  if (version != std::array<Byte, 4>{0xd4, 0x09, 0x12, 0x1a})
    throw std::runtime_error("USBPV v3 requires MCU firmware 2026.12.09.212; "
                             "check the board with usbpv3-cli list");

  // Volatile configuration only. Length is split across wValue and wIndex.
  stop_fifo();
  command(0x79, 2);
  static_assert(sizeof(kCh56xFpga) == 639567);
  command(0x73, sizeof(kCh56xFpga) & 0xffff, (sizeof(kCh56xFpga) >> 16) << 8);
  for (std::size_t offset = 0; offset < sizeof(kCh56xFpga); offset += 4096)
    write_image(kCh56xFpga + offset, static_cast<int>(
        std::min<std::size_t>(4096, sizeof(kCh56xFpga) - offset)));
  const auto deadline = std::chrono::steady_clock::now() + 1s;
  for (;;) {
    Byte status[2];
    control(0xc0, 0x75, 0, 0, status, 2);
    if ((status[0] & 15) == 3) break;
    if (std::chrono::steady_clock::now() >= deadline)
      throw std::runtime_error("FPGA configuration did not complete");
    std::this_thread::sleep_for(10ms);
  }
  command(0x74);
  std::this_thread::sleep_for(200ms);
  command(0x79, 1);
  check_identity();
  stop_fifo();
  write_window(kCapture, 0);
  write_window(kCapture, 0x0e);
  if (!automatic_) {
    constexpr Byte phy[] = {0x48, 0x45, 0x46};
    const Byte speed = options.fs_pre ? 0x47 : phy[options.speed];
    write_window(kCapture, 0);
    write_window(0xe4, speed | 0x80);
    const auto limit = std::chrono::steady_clock::now() + 500ms;
    while ((read_window(0xe5) & 7) != 2) {
      if (std::chrono::steady_clock::now() >= limit)
        throw std::runtime_error("v3 PHY speed switch failed");
      std::this_thread::sleep_for(1ms);
    }
    if (read_window(0xe4) != speed) throw std::runtime_error("v3 PHY speed readback mismatch");
  }
  set_filters(options);
  write_window(kIoEnable, options.io_mask);
  if (read_window(kIoEnable) != options.io_mask) throw std::runtime_error("v3 IO enable mismatch");
  // Discard residual monitor bytes only while the new capture and FIFO
  // are both stopped. Never search for a new boundary inside payload.
  flush_input();
  command(0x79, 1);
}

void V3Controller::start() {
  stopped_ = false;
  write_window(kCapture, automatic_ ? 0x11 : 1);
  if (!(read_window(kStatus) & 1)) throw std::runtime_error("v3 capture did not start");
}

void V3Controller::begin_stop() {
  // Disabling capture mid-burst can strand complete records in the FPGA.
  // Block new transactions and IO edges, keeping the stream and reads live.
  Byte gate[] = {8, 0x30, 9, 0, 8, kFilter, 9, static_cast<Byte>(filter_mode_ | 4),
                 8, kIoEnable, 9, 0};
  control(0x40, kBatch, 0, 0, gate, sizeof(gate));
  stop_started_ = std::chrono::steady_clock::now();
}

void V3Controller::check_stop_deadline() {
  using namespace std::chrono_literals;
  const auto elapsed = std::chrono::steady_clock::now() - stop_started_;
  // Bus events can keep arriving even with all transaction types disabled.
  if (!stopped_ && elapsed >= 250ms) stop_capture();
  if (elapsed >= 2s) throw std::runtime_error("timed out draining v3 capture bytes");
}

void V3Controller::stop_capture() {
  if (stopped_) return;
  write_window(kCapture, 0);
  if (read_window(kStatus) & 1) throw std::runtime_error("v3 capture did not stop");
  stopped_ = true;
}

void V3Controller::stop_fifo() { command(0x78); }

bool V3Controller::drained(std::uint32_t received) {
  // The byte counter wraps at 4 GiB. Check it both before disabling the
  // engine and again afterwards, including records emitted by stop itself.
  Byte count[4];
  read_registers(0x38, count, 4, true);
  const std::uint32_t sent = count[0] | (count[1] << 8) | (count[2] << 16) |
                             (std::uint32_t(count[3]) << 24);
  if (received != sent) return false;
  if (!stopped_) {
    stop_capture();
    return false;
  }
  // Check independent counters even if a loss report could not be delivered.
  read_registers(0x44, count, 4, true);
  if (little24(count) || count[3]) throw std::runtime_error("v3 hardware reported FIFO drops");
  Byte select[] = {10, 1, 8, 0xf9};
  control(0x40, kBatch, 0, 0, select, sizeof(select));
  read_registers(9, count, 4, false);
  if (little24(count) || count[3]) throw std::runtime_error("v3 hardware reported SDRAM drops");
  return true;
}
}  // namespace usbpv::native
