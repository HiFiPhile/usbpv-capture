#pragma once
#include "usbpv_capture_queue.hpp"
#include "usbpv_native.hpp"

namespace usbpv {
// In FS_PRE the FPGA delivers each low-speed packet as a separate group.
// Only the token carries the address, and only the handshake identifies
// a NAK. Keep the token and optional DATA packet until the response arrives.
class PreCapture {
 public:
  PreCapture(CaptureContext& context, const native::CaptureOptions& options)
      : context_(context), options_(options) {}

  native::CaptureOptions hardware_options() const {
    auto options = options_;
    options.filters.clear();
    options.flags |= UPV_FLAG_NAK;
    return options;
  }

  static bool service(void* opaque, bool force) {
    return service_callback_batch(&static_cast<PreCapture*>(opaque)->context_, force);
  }

  static long UPV_CB receive(void* opaque, unsigned long seconds, unsigned long ns,
                            const void* data, unsigned long length, long status) {
    auto& self = *static_cast<PreCapture*>(opaque);
    auto& context = self.context_;
    // Let the regular callback handle arming, IO, loss and malformed packets.
    // A token received before readiness or an IO trigger must stay excluded.
    const auto type = GetPacketType(status);
    if (type != UPV_DATA_PACKET || !data || !length || length > kMaxPacketBytes ||
        (status & 0xf00) || GetPacketSpeed(status) != UPV_SPD_LOW ||
        !context.accepting.load(std::memory_order_acquire) ||
        (context.trigger.channel >= 0 && !context.triggered)) {
      if (type != kIoEvent) self.finish_transaction();
      return packet_callback(&context, seconds, ns, data, length, status);
    }

    return self.filter_packet(seconds, ns, static_cast<const std::uint8_t*>(data), length, status);
  }

  // Only after the reader has joined. Preserve incomplete transactions
  // at the capture boundary, without inventing a handshake.
  void finish() {
    finish_transaction();
    flush_callback_batch(&context_);
  }

 private:
  long filter_packet(unsigned long seconds, unsigned long ns, const std::uint8_t* bytes,
                     unsigned long length, long status) {
    const auto pid = bytes[0];
    const bool token = length == 3 && (pid == 0x69 || pid == 0xe1 || pid == 0x2d);
    const bool payload = pid == 0xc3 || pid == 0x4b;
    const bool handshake = length == 1 && (pid == 0xd2 || pid == 0x5a || pid == 0x1e);
    const auto now = seconds * 1000000000ULL + ns;
    // A low-speed transaction cannot carry over to another 1 ms frame.
    // Preserve a partial exchange if another token or unrelated packet arrives.
    if (count_ && ((!payload && !handshake) || now - start_ >= 1000000 ||
                   (payload && count_ == pending_.size())))
      finish_transaction();

    if (token) {
      start_ = now;
      keep_ = matches(bytes[1] & 127, (bytes[1] >> 7) | ((bytes[2] & 7) << 1));
    }
    if (token || (payload && count_)) {
      auto& slot = pending_[count_++];
      slot.seconds = static_cast<std::uint32_t>(seconds);
      slot.nanoseconds = static_cast<std::uint32_t>(ns);
      slot.status = static_cast<std::int32_t>(status);
      slot.length = static_cast<std::uint16_t>(length);
      std::memcpy(slot.data.data(), bytes, length);
      return 0;
    }
    if (handshake && pid == 0x5a && !(options_.flags & UPV_FLAG_NAK)) {
      count_ = 0;
      return 0;
    }
    // An unaddressed packet at the start of a trace cannot match an endpoint.
    const bool keep = count_ ? keep_ : options_.filters.empty();
    finish_transaction();
    return keep ? packet_callback(&context_, seconds, ns, bytes, length, status) : 0;
  }

  bool matches(unsigned address, unsigned endpoint) const {
    if (options_.filters.empty()) return true;
    for (const auto& pair : options_.filters) {
      if ((pair.address == UPV_NO_ADDR || pair.address == address) &&
          (pair.endpoint == UPV_NO_EP || pair.endpoint == endpoint))
        return options_.accept;
    }
    return !options_.accept;
  }

  void finish_transaction() {
    if (keep_) {
      for (std::size_t i = 0; i < count_; ++i) {
        const auto& p = pending_[i];
        packet_callback(&context_, p.seconds, p.nanoseconds, p.data.data(), p.length, p.status);
      }
    }
    count_ = 0;
  }

  CaptureContext& context_;
  const native::CaptureOptions& options_;
  std::array<PacketSlot, 2> pending_;
  std::size_t count_ = 0;
  std::uint64_t start_ = 0;
  bool keep_ = false;
};
}  // namespace usbpv
