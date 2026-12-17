#pragma once
#include "usbpv_lib.h"
#include <cstdint>
#include <string>
#include <vector>

namespace usbpv::native {
struct EndpointFilter {
  std::uint8_t address = UPV_NO_ADDR;
  std::uint8_t endpoint = UPV_NO_EP;
};

struct CaptureOptions {
  std::string serial;
  UPV_CaptureSpeed speed = UPV_Cap_Speed_Auto;
  bool fs_pre = false;  // Decode low-speed traffic behind a full-speed hub.
  std::uint8_t flags = UPV_FLAG_ALL & ~(UPV_FLAG_SOF | UPV_FLAG_NAK);
  std::uint8_t io_mask = 0;
  bool accept = true;
  std::vector<EndpointFilter> filters;
};

const char* UPV_CALL list_devices();
// Return true while a partial batch is pending. Forced service publishes the
// tail on idle waits, stop, and errors. The caller chooses its batching deadline.
using BatchService = bool (*)(void*, bool force);
UPV_HANDLE open_device(const CaptureOptions&, void*, pfn_packet_handler,
                       BatchService = nullptr);
int UPV_CALL close_device(UPV_HANDLE);
int UPV_CALL get_monitor_speed(UPV_HANDLE);
int UPV_CALL get_last_error();
const char* UPV_CALL get_error_string(int);
bool failed(UPV_HANDLE);
}  // namespace usbpv::native
