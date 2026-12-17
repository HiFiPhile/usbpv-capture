#include "usbpv_protocol.hpp"
#include <algorithm>
#include <cstring>

namespace usbpv {
namespace {
std::size_t padded(std::size_t payload) { return (6 + payload + 3) & ~std::size_t(3); }
unsigned little16(const std::uint8_t* p) { return p[0] | (p[1] << 8); }
}

bool ProtocolParser::fail(const char* error) {
  error_ = error;
  return false;
}

void ProtocolParser::timestamp(std::uint64_t ticks, bool full, std::uint64_t host_ns) {
  // Sync and IO carry all 56 bits. Packets and bus events carry the low
  // 24 bits. Sync arrives every 100 ms, within half a 24-bit clock period.
  if (!full && have_time_) {
    const auto delta = static_cast<std::int32_t>((ticks - ticks_ + 0x800000) & 0xffffff) - 0x800000;
    ticks = ticks_ + delta;
  }
  if (!have_time_) {
    first_ticks_ = ticks;
    epoch_ns_ = host_ns;
    have_time_ = true;
  }
  ticks_ = ticks;
  const auto elapsed = static_cast<std::int64_t>(ticks - first_ticks_);
  // Convert at 60 MHz without rounding each interval separately.
  last_ns_ = epoch_ns_ + (elapsed * 50 + (elapsed >= 0 ? 2 : -2)) / 3;
}

void ProtocolParser::emit(const std::uint8_t* data, std::size_t size, int status) const {
  callback_(context_, static_cast<unsigned long>(last_ns_ / 1000000000ULL),
            static_cast<unsigned long>(last_ns_ % 1000000000ULL), data,
            static_cast<unsigned long>(size), status | speed_);
}

std::size_t ProtocolParser::record_size(const std::uint8_t* record) {
  if (record[0] == 0xa0) {
    const unsigned count = record[6], bytes = little16(record + 7);
    if (little16(record + 1) != 8 || !count || count > 7 || bytes % 4 ||
        bytes < count * 8 || bytes > count * padded(max_packet)) return 0;
    return 12 + bytes;
  }
  if (record[0] < 0xe1 || record[0] > 0xe5) return 0;
  const unsigned length = record[0] == 0xe3 ? 4 : 8;
  return little16(record + 4) == length ? padded(length) : 0;
}

bool ProtocolParser::decode(const std::uint8_t* record, std::size_t size,
                            std::uint64_t host_ns) {
  if (record[0] == 0xa0) {
    std::size_t offset = 12;
    const unsigned count = record[6];
    const std::uint8_t* packets[7];
    for (unsigned i = 0; i < count; ++i) {
      if (offset + 6 > size) return fail("short v3 packet header");
      packets[i] = record + offset;
      const auto length = little16(packets[i] + 4);
      if (!length || length > max_packet) return fail("invalid v3 packet length");
      offset += padded(length);
    }
    if (offset != size) return fail("v3 transaction length mismatch");
    for (unsigned i = 0; i < count; ++i) {
      const auto* packet = packets[i];
      timestamp(little24(packet + 1), false, host_ns);
      emit(packet + 6, little16(packet + 4), (packet[0] & 0xc0) << 2);
    }
    return true;
  }

  const auto* data = record + 6;
  int type;
  switch (record[0]) {
    case 0xe1:
      timestamp(little56(data), true, host_ns);
      return true;  // Clock maintenance must not keep an idle capture alive.
    case 0xe2:
      timestamp(little56(data), true, host_ns);
      type = kIoEvent;
      break;
    case 0xe3:
      timestamp(little24(record + 1), false, host_ns);
      type = kBusEvent;
      if (data[0] == 10) speed_ = packet_speed(data[2]);
      if (data[0] == 5 && data[1] <= 1) type = data[1] ? UPV_RESET_END : UPV_RESET_BEGIN;
      if (data[0] == 7 && data[1] <= 1) type = data[1] ? UPV_SUSPEND_END : UPV_SUSPEND_BEGIN;
      break;
    default:
      // Neither loss report has ticks. Do not advance the capture clock.
      if (!have_time_) last_ns_ = host_ns;
      type = record[0] == 0xe4 ? UPV_OVERFLOW : kDroppedEvent;
      break;
  }
  emit(data, record[4], type << 4);
  return true;
}

bool ProtocolParser::feed(const std::uint8_t* data, std::size_t size,
                          std::uint64_t host_ns) {
  if (!error_.empty()) return false;
  while (size) {
    const auto* record = used_ ? record_.data() : data;
    const std::size_t header = record[0] == 0xa0 ? 12 : 6;
    if (used_ + size < header || (used_ && used_ < header)) {
      const auto n = std::min(size, header - used_);
      std::memcpy(record_.data() + used_, data, n);
      data += n;
      size -= n;
      used_ += n;
      if (used_ < header) break;
      record = record_.data();
    }
    const auto total = record_size(record);
    if (!total) return fail("invalid v3 stream header");
    if (used_ || size < total) {
      const auto n = std::min(size, total - used_);
      std::memcpy(record_.data() + used_, data, n);
      data += n;
      size -= n;
      used_ += n;
      if (used_ < total) break;
      record = record_.data();
      used_ = 0;
    } else {
      data += total;
      size -= total;
    }
    if (!decode(record, total, host_ns)) return false;
    started_ = true;
  }
  return true;
}

bool ProtocolParser::finish() {
  if (!error_.empty()) return false;
  if (used_) return fail("truncated v3 stream record");
  return true;
}
}  // namespace usbpv
