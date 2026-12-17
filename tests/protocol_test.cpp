#include "usbpv_protocol.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
void require(bool ok, const char* what) {
  if (!ok) { std::cerr << what << '\n'; std::exit(1); }
}
struct Packet {
  std::uint64_t ns;
  long status;
  Bytes bytes;
};
long UPV_CB receive(void* context, unsigned long seconds, unsigned long nanos,
                    const void* bytes, unsigned long size, long status) {
  auto& packets = *static_cast<std::vector<Packet>*>(context);
  const auto* begin = static_cast<const std::uint8_t*>(bytes);
  packets.push_back({seconds * 1000000000ULL + nanos, status, Bytes(begin, begin + size)});
  return 0;
}

void framing() {
  // Captured full-speed SETUP and DATA0 transaction, bracketed by a
  // speed event and synthetic IO, suspend, reset and loss reports.
  const Bytes wire{
    0xe3,0x70,0x14,0x9d,4,0,10,2,1,0,0,0,
    0xa0,8,0,0x8d,0,0x80,2,32,0,0,0,0,
    0x1d,0x7d,0x14,0x9d,3,0,0x2d,0,0x10,0,0,0,
    0x23,0x40,0x15,0x9d,11,0,0xc3,0x80,6,0,1,0,0,0x40,0,0xdd,0x94,0,0,0,
    0xe2,0x43,0x15,0x9d,8,0,0x43,0x15,0x9d,0,0,0,0,0x0d,0,1,
    0xe3,0x46,0x15,0x9d,4,0,5,0,0,0,0,0,
    0xe3,0x49,0x15,0x9d,4,0,5,1,5,0,0,0,
    0xe3,0x4c,0x15,0x9d,4,0,7,0,0,0,0,0,
    0xe3,0x4f,0x15,0x9d,4,0,7,1,5,0,0,0,
    0xe4,0,0,0,8,0,4,5,6,7,8,9,10,11,0,0,
    0xe5,0,0,0,8,0,2,0,1,2,3,4,0,0,0,0};
  auto check = [&](std::size_t split, std::size_t chunk) {
    std::vector<Packet> packets;
    usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_Auto);
    require(parser.feed(wire.data(), split, 1000000000), "first split");
    for (auto pos = split; pos < wire.size(); pos += chunk)
      require(parser.feed(wire.data() + pos, std::min(chunk, wire.size() - pos), 1000000000),
              "split v3 record");
    require(parser.started() && parser.finish() && packets.size() == 10, "record count");
    require(packets[0].status == ((usbpv::kBusEvent << 4) | UPV_SPD_FULL), "speed change");
    require(packets[1].bytes == Bytes{0x2d,0,0x10} && packets[1].status == UPV_SPD_FULL,
            "token speed and bytes");
    require(packets[2].bytes == Bytes{0xc3,0x80,6,0,1,0,0,0x40,0,0xdd,0x94} &&
            packets[2].ns - packets[1].ns == 3250, "data and timing");
    require(GetPacketType(packets[3].status) == usbpv::kIoEvent && packets[3].bytes.back() == 13 &&
            packets[3].ns - packets[2].ns == 50, "IO edge and clock");
    for (int i = 0; i < 4; ++i)
      require(GetPacketType(packets[4+i].status) == i+1, "reset/suspend phase");
    require(packets[8].ns == packets[7].ns && packets[9].ns == packets[7].ns &&
            GetPacketType(packets[8].status) == UPV_OVERFLOW &&
            GetPacketType(packets[9].status) == usbpv::kDroppedEvent, "untimed losses");
  };
  for (std::size_t split = 0; split <= wire.size(); ++split) check(split, wire.size());
  for (std::size_t chunk = 1; chunk <= 65; ++chunk) check(0, chunk);
}

void already_high_speed() {
  // First IO edge and HID transaction on the NanoCH32V305 in auto mode.
  // The FPGA emitted no speed record before the IN/DATA0/ACK.
  const Bytes wire{
    0xe2,0x3d,0x55,9,8,0,0x3d,0x55,9,0,0,0,0,7,0,0,
    0xa0,8,0,0x99,5,1,3,40,0,0,0,0,
    0x19,0x4d,0xe3,0x0a,3,0,0x69,0x85,0x60,0,0,0,
    0x23,0x72,0xe3,0x0a,11,0,0xc3,0x55,0x50,0x56,0x33,0x26,7,3,0xa5,0x58,0xc2,0,0,0,
    0x32,0x93,0xe3,0x0a,1,0,0xd2,0,
    0xe3,0xa0,0xe3,0x0a,4,0,10,2,1,0,0,0,
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,0xb0,0xe3,0x0a,1,0,0xd2,0};
  std::vector<Packet> packets;
  usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_Auto);
  require(parser.feed(wire.data(), wire.size(), 1000000000) && parser.finish() &&
          packets.size() == 6, "high-speed startup stream");
  for (int i = 0; i < 4; ++i)
    require(GetPacketSpeed(packets[i].status) == UPV_SPD_HIGH, "missing initial HS speed");
  require(packets[5].status == UPV_SPD_FULL, "auto must keep tracking speed changes");
}

void split_interrupt() {
  // Captured at the HS upstream port of hub 5. Port 2 serves a low-speed
  // HID device at 15:1. Both halves must stay on the high-speed interface.
  const Bytes wire{
    0xa0,8,0,9,0x8f,0x81,2,24,0,0,0,0,
    0x18,0xbc,6,0x2d,4,0,0x78,5,0x82,0xfe,0,0,
    0x19,0xd7,6,0x2d,3,0,0x69,0x8f,0xa8,0,0,0,
    0xa0,8,0,0x99,0x8f,1,3,44,0,0,0,0,
    0x18,0x1f,0x42,0x2d,4,0,0x78,0x85,0x82,0x26,0,0,
    0x19,0x39,0x42,0x2d,3,0,0x69,0x8f,0xa8,0,0,0,
    0x23,0x53,0x42,0x2d,11,0,0xc3,0x55,0x50,0x56,0x33,0x24,2,0,0xa5,0x49,0x8b,0,0,0};
  for (std::size_t split = 0; split <= wire.size(); ++split) {
    std::vector<Packet> packets;
    usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_Auto);
    require(parser.feed(wire.data(), split, 1000000000) &&
            parser.feed(wire.data() + split, wire.size() - split, 1000000000) &&
            parser.finish() && packets.size() == 5, "split interrupt framing");
    for (const auto& packet : packets)
      require(packet.status == UPV_SPD_HIGH, "downstream speed leaked onto HS link");
    require(packets[2].ns - packets[0].ns == 253384, "split timing changed");
    require(packets[0].bytes == Bytes{0x78,5,0x82,0xfe} &&
            packets[2].bytes == Bytes{0x78,0x85,0x82,0x26} &&
            packets[1].bytes == Bytes{0x69,0x8f,0xa8} && packets[1].bytes == packets[3].bytes &&
            packets[4].bytes == Bytes{0xc3,0x55,0x50,0x56,0x33,0x24,2,0,0xa5,0x49,0x8b},
            "split tokens, inner IN or data changed");
  }
}

void lengths_and_flags() {
  Bytes wire;
  for (unsigned length = 1; length <= 1050; ++length) {
    const unsigned size = (length + 9) & ~3u;
    const unsigned ticks = length * 7500;
    wire.insert(wire.end(), {0xa0,8,0,5,0,0,1,std::uint8_t(size),std::uint8_t(size >> 8),0,0,0,
        std::uint8_t(0x15 | (length << 6)), std::uint8_t(ticks), std::uint8_t(ticks >> 8),
        std::uint8_t(ticks >> 16), std::uint8_t(length), std::uint8_t(length >> 8)});
    for (unsigned j = 0; j < length; ++j) wire.push_back(std::uint8_t(j));
    while (wire.size() % 4) wire.push_back(0xa5);
  }
  for (auto chunk : {std::size_t(17), std::size_t(257), wire.size()}) {
    std::vector<Packet> packets;
    usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_High);
    for (std::size_t pos = 0; pos < wire.size(); pos += chunk)
      require(parser.feed(wire.data() + pos, std::min(chunk, wire.size()-pos), 1000000000),
              "all-length decode");
    require(parser.finish() && packets.size() == 1050, "all-length count");
    for (unsigned i = 0; i < packets.size(); ++i) {
      require(packets[i].ns == 1000000000ULL + i * 125000 &&
              packets[i].status == (UPV_SPD_HIGH | (((i+1) & 3) << 8)), "time and flags");
      require(packets[i].bytes.size() == i+1, "packet size");
      for (unsigned j = 0; j <= i; ++j)
        require(packets[i].bytes[j] == std::uint8_t(j), "packet bytes");
    }
  }
}

void clocks() {
  const Bytes wire{
    0xe1,0xfe,255,255,8,0,0xfe,255,255,0,0,0,0,0,0,0,
    0xe3,1,0,0,4,0,10,2,6,0,0,0,
    0xe4,0,0,0,8,0,1,0,0,0,0,0,0,0,0,0,
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,4,0,0,1,0,0xd2,0,
    0xe1,4,0,0,8,0,4,0,0,3,0,0,0,0,0,0,
    0xe2,7,0,0,8,0,7,0,0,3,0,0,0,5,0,0};
  std::vector<Packet> packets;
  usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_Auto);
  require(parser.feed(wire.data(), 16, 999999990) && packets.empty(), "sync is not activity");
  require(parser.feed(wire.data()+16, wire.size()-16, 3000000000ULL) &&
          parser.finish() && packets.size() == 4, "sync stream");
  require(packets[0].ns == 1000000040 && packets[1].ns == packets[0].ns &&
          packets[2].ns == 1000000090 && packets[2].status == UPV_SPD_LOW,
          "24-bit wrap and low-speed selection");
  require(packets[3].ns == 999999990ULL + ((2ULL * 0x1000000 + 9) * 50 + 2) / 3,
          "56-bit sync across multiple wraps");
}

void malformed() {
  const std::vector<Bytes> bad{
    {0x90,0,0,0,0,0}, {0xe2,0,0,0,7,0}, {0xe3,0,0,0,0xff,0xff},
    {0xa0,8,0,0,0,0,0,0,0,0,0,0}, {0xa0,8,0,0,0,0,8,64,0,0,0,0},
    {0xa0,8,0,0,0,0,1,9,0,0,0,0}, {0xa0,8,0,0,0,0,1,0xfc,0xff,0,0,0},
    {0xa0,8,0,0,0,0,1,8,0,0,0,0,0x32,0,0,0,0,0,0,0},
    {0xa0,8,0,0,0,0,2,16,0,0,0,0,0x32,0,0,0,1,0,0xd2,0,0x32,0,0,0,3,0,0xd2,0},
    {0xe1,0,0,0,8,0,0}, {0xa0,8,0,0,0,0,1,8,0,0,0,0,0x32,0,0}};
  for (const auto& wire : bad) {
    for (std::size_t split = 0; split <= wire.size(); ++split) {
      std::vector<Packet> packets;
      usbpv::ProtocolParser parser(&packets, receive, UPV_Cap_Speed_High);
      parser.feed(wire.data(), split, 0);
      parser.feed(wire.data() + split, wire.size() - split, 0);
      require(!parser.finish() && !parser.error().empty() && packets.empty(), "invalid group emitted");
      require(!parser.feed(wire.data(), 0, 0), "sticky error");
    }
  }
}
}  // namespace
int main() {
  framing(); already_high_speed(); split_interrupt(); lengths_and_flags(); clocks(); malformed();
  std::cout << "v3 protocol tests passed\n";
}
