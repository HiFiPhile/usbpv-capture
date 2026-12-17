// Run the CLI with deterministic v3 input. Replaying during close also
// checks that the capture accepts records while draining the device.
#include "usbpv_native.hpp"
#include "usbpv_protocol.hpp"
#include <memory>

namespace usbpv::native {
struct Replay {
  ProtocolParser parser;
  void* context;
  BatchService service;
  bool loss;
  bool pre;
};
const char* UPV_CALL list_devices() { return "TEST,LOSS,PRE"; }

UPV_HANDLE open_device(const CaptureOptions& options, void* context,
                       pfn_packet_handler callback, BatchService service) {
  auto replay = std::make_unique<Replay>(Replay{
      ProtocolParser(context, callback, options.speed), context, service, options.serial == "LOSS",
      options.fs_pre});
  if (options.fs_pre) {
    if (options.speed != UPV_Cap_Speed_Low || !options.filters.empty() ||
        !(options.flags & UPV_FLAG_NAK)) return nullptr;
    return replay.release();
  }
  const std::uint8_t start[] = {
    0xe3,0,0,0,4,0,10,2,1,0,0,0,  // full-speed lock during startup
    0xe2,3,0,0,8,0,3,0,0,0,0,0,0,5,0,0};  // rising before ready
  if (!replay->parser.feed(start, sizeof(start), 1000000000)) return nullptr;
  service(context, true);
  return replay.release();
}
int UPV_CALL close_device(UPV_HANDLE handle) {
  std::unique_ptr<Replay> replay(static_cast<Replay*>(handle));
  const std::uint8_t tail[] = {
    0xe2,6,0,0,8,0,6,0,0,0,0,0,0,4,0,0, // IO0 falling
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,9,0,0,1,0,0xd2,0,
    0xe2,12,0,0,8,0,12,0,0,0,0,0,0,5,0,0, // IO0 rising
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,15,0,0,1,0,0xd2,0,
    0xe3,18,0,0,4,0,10,2,6,0,0,0, // full to low
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,21,0,0,1,0,0xd2,0,
    0xe3,24,0,0,4,0,10,2,8,0,0,0, // low to high
    0xa0,8,0,5,0,0,1,8,0,0,0,0,0x32,27,0,0,1,0,0xd2,0};
  const std::uint8_t loss[] = {
    0xe4,0,0,0,8,0,4,2,0,0,1,2,3,4,0,0,
    0xe5,0,0,0,8,0,1,0,1,1,0,0,0,0,0,0};
  auto& parser = replay->parser;
  if (replay->pre) {
    // Raw upstream FS_PRE records. IN, DATA0 and ACK each have a separate
    // transaction header, followed by another IN and a standalone NAK.
    const std::uint8_t wire[] = {
      0xa0,8,0,9,15,0x81,1,12,0,0,0,0, 0x19,0xba,0xa1,3,3,0,0x69,0x8f,0xa8,0,0,0,
      0xa0,8,0,0x80,0,0x40,1,20,0,0,0,0, 0x23,0xfa,0xa7,3,11,0,
      0xc3,0x55,0x50,0x56,0x33,0xe9,5,1,0xa5,0xc7,0x76,0,0,0,
      0xa0,8,0,0x10,0,0x40,1,8,0,0,0,0, 0x32,0x12,0xb8,3,1,0,0xd2,0,
      0xa0,8,0,9,15,0x81,1,12,0,0,0,0, 0x19,0xba,0xf4,10,3,0,0x69,0x8f,0xa8,0,0,0,
      0xa0,8,0,0x20,0,0x40,1,8,0,0,0,0, 0x3a,0xd2,0xfa,10,1,0,0x5a,0};
    for (const auto& byte : wire) {
      parser.feed(&byte, 1, 1000000000);
      replay->service(replay->context, true);
    }
  } else {
    parser.feed(tail, sizeof(tail), 1000000000);
  }
  if (replay->loss) parser.feed(loss, sizeof(loss), 1000000000);
  replay->service(replay->context, true);
  return parser.finish() ? 0 : -1;
}
int UPV_CALL get_monitor_speed(UPV_HANDLE) { return 1; }
int UPV_CALL get_last_error() { return -1; }
const char* UPV_CALL get_error_string(int) { return "fixture error"; }
bool failed(UPV_HANDLE) { return false; }
}  // namespace usbpv::native
