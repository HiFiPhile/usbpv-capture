#pragma once
#include "usbpv_device_scan.hpp"
#include "usbpv_native.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace usbpv::native::detail {
struct ControlTimeout : std::runtime_error {
  explicit ControlTimeout(std::uint8_t request)
      : std::runtime_error("CH56x control transfer timeout on request " + std::to_string(request)) {}
};

// Retry a configuration timeout or malformed first record only once.
// Never repeat an individual write or resynchronize inside an active stream.
template <typename Device>
UPV_HANDLE start_device(const std::vector<std::string>& paths, const CaptureOptions& options,
                        void* context, pfn_packet_handler callback, BatchService service) {
  for (int attempt = 0; ; ++attempt) {
    auto device = find_device<Device>(paths, options.serial);
    try {
      device->configure(options);
    } catch (const ControlTimeout& ex) {
      if (attempt) throw;
      std::fprintf(stderr, "warning: %s, restarting configuration once\n", ex.what());
      continue;
    }
    device->batch_service = service;
    device->worker = std::thread(&Device::capture, device.get(), context, callback, options.speed);
    std::unique_lock<std::mutex> lock(device->mutex);
    if (!device->ready.wait_for(lock, std::chrono::seconds(4), [&] {
          return device->started || device->broken.load(std::memory_order_acquire);
        }))
      throw std::runtime_error("native capture startup timed out");
    if (device->error.empty()) return device.release();
    if (attempt || !device->invalid_first_record) throw std::runtime_error(device->error);
    std::fprintf(stderr, "warning: %s before first record, restarting capture once\n",
                 device->error.c_str());
    // The lock releases first, then Device joins the worker, reaps every
    // pending read and closes the handle before the next open.
  }
}
}  // namespace usbpv::native::detail
