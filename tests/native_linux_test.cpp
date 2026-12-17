// Exercise the real Linux backend with deterministic libusb completions/faults.
// No hardware is opened. Assertions stay enabled in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "usbpv_native.hpp"
#include <libusb.h>
#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <thread>
#include <vector>

namespace {
enum class Fault { None, Submit, Completion, Malformed, BadFirstOnce, BadAfterData,
                   ConfigTimeout, ConfigTimeoutOnce, StopTimeout, StopGate, PendingGroup, PendingEvent,
                   NoStart, NoStop, BadVersion, BadEcho, BadIo, MissingTail, FifoDrop, SdramDrop };
Fault fault;
int submit_count, fail_submit, allocations, claims, callbacks, forced_flushes;
bool streaming;
unsigned char capture_types, capture_io;
bool gate_applied;
bool dma_enabled = true;
unsigned short monitor_packet_size = 512;
int dma_allocations;
std::deque<libusb_transfer*> pending;
std::vector<unsigned char> stream;
std::array<unsigned char, 256> window;
std::array<unsigned char, 20> response;
unsigned char address;
unsigned image_bytes, sent, loads;
std::array<unsigned, 8> groups;
libusb_device* devices[] = {reinterpret_cast<libusb_device*>(1), nullptr};
libusb_endpoint_descriptor endpoints[2]{};
libusb_interface_descriptor alt{};
libusb_interface iface{};
libusb_config_descriptor config{};
void reset(Fault f = Fault::None, int at = 0) {
  assert(pending.empty() && allocations == 0 && claims == 0 && dma_allocations == 0);
  fault = f; fail_submit = at; submit_count = callbacks = forced_flushes = 0;
  streaming = gate_applied = false; stream.clear();
  window = {}; groups = {};
  image_bytes = sent = address = loads = 0;
  window[0] = 0x5a; window[1] = 0xa5; window[2] = 2;
  window[0xe0] = 0x43; window[0xe1] = 2; window[0xe5] = 2;
  if (fault == Fault::SdramDrop) window[0xf9] = 1;
}
long UPV_CB packet(void*, unsigned long, unsigned long, const void*, unsigned long, long) {
  ++callbacks;
  return 0;
}
bool service(void*, bool force) {
  if (force) ++forced_flushes;
  return false;
}
}

extern "C" {
int LIBUSB_CALL libusb_init(libusb_context** c) { *c = reinterpret_cast<libusb_context*>(1); return 0; }
void LIBUSB_CALL libusb_exit(libusb_context*) {}
ssize_t LIBUSB_CALL libusb_get_device_list(libusb_context*, libusb_device*** list) { *list = devices; return 1; }
void LIBUSB_CALL libusb_free_device_list(libusb_device**, int) {}
uint8_t LIBUSB_CALL libusb_get_bus_number(libusb_device*) { return 1; }
uint8_t LIBUSB_CALL libusb_get_device_address(libusb_device*) { return 2; }
int LIBUSB_CALL libusb_get_device_descriptor(libusb_device*, libusb_device_descriptor* d) {
  *d = {}; d->idVendor = 0x16c0; d->idProduct = 0x05dc; d->bcdDevice = 0x1701;
  d->iManufacturer = 1; d->iSerialNumber = 2; d->iProduct = 3; return 0;
}
int LIBUSB_CALL libusb_open(libusb_device*, libusb_device_handle** handle) {
  *handle = reinterpret_cast<libusb_device_handle*>(1); return 0;
}
void LIBUSB_CALL libusb_close(libusb_device_handle*) { assert(pending.empty()); }
int LIBUSB_CALL libusb_get_active_config_descriptor(libusb_device*, libusb_config_descriptor** out) {
  endpoints[0].bEndpointAddress = 0x81; endpoints[1].bEndpointAddress = 1;
  for (auto& ep : endpoints) { ep.bmAttributes = LIBUSB_TRANSFER_TYPE_BULK; ep.wMaxPacketSize = monitor_packet_size; }
  alt.bNumEndpoints = 2; alt.endpoint = endpoints;
  iface.num_altsetting = 1; iface.altsetting = &alt;
  config.bNumInterfaces = 1; config.interface = &iface; *out = &config; return 0;
}
void LIBUSB_CALL libusb_free_config_descriptor(libusb_config_descriptor*) {}
int LIBUSB_CALL libusb_claim_interface(libusb_device_handle*, int) {
  if (claims) return LIBUSB_ERROR_BUSY;
  ++claims; return 0;
}
int LIBUSB_CALL libusb_release_interface(libusb_device_handle*, int) { --claims; return 0; }
int LIBUSB_CALL libusb_set_interface_alt_setting(libusb_device_handle*, int, int) { return 0; }
int LIBUSB_CALL libusb_control_transfer(libusb_device_handle*, uint8_t type, uint8_t request,
                                       uint16_t value, uint16_t index, unsigned char* data,
                                       uint16_t size, unsigned int) {
  if (request == LIBUSB_REQUEST_GET_DESCRIPTOR) {
    const char* text = (value & 255) == 1 ? "tusb.org" : (value & 255) == 3 ? "USB Packet Viewer" : "TEST";
    const auto n = std::strlen(text);
    assert(size >= 2 + 2 * n);
    data[0] = static_cast<unsigned char>(2 + 2 * n); data[1] = LIBUSB_DT_STRING;
    for (std::size_t i = 0; i < n; ++i) { data[2 + i * 2] = text[i]; data[3 + i * 2] = 0; }
    return data[0];
  }
  if (request == 0x75) {
    assert(type == 0xc0);
    if (index == 1) {
      assert(size == 4);
      const unsigned char version[] = {0xd4, 9, 0x12, 0x1a};
      std::memcpy(data, version, 4);
      if (fault == Fault::BadVersion) data[0]--;
    } else {
      assert(size == 2 && image_bytes == 639567);
      if (fault == Fault::ConfigTimeout || (fault == Fault::ConfigTimeoutOnce && loads == 1))
        return LIBUSB_ERROR_TIMEOUT;
      data[0] = 3; data[1] = 7;
    }
  } else if (request == 0x7c) {
    assert(size <= response.size() && size % 2 == 0);
    if (type == 0xc0) {
      std::copy_n(response.begin(), size, data);
      if (fault == Fault::BadEcho) data[0] ^= 1;
    } else for (unsigned i = 0; i < size; i += 2) {
      const auto reg = data[i], v = data[i + 1];
      if (value == 1) {
        response[i] = reg;
        if (reg == 0x80) response[i + 1] = 0x55;
        else if (reg == 0xff) response[i + 1] = 0xa5;
        else if (reg == 0x89) response[i + 1] = window[address++];
        else if (reg >= 0xc4 && reg <= 0xc7) response[i + 1] = fault == Fault::FifoDrop;
        else if (reg >= 0xb8 && reg <= 0xbb)
          response[i + 1] = static_cast<unsigned char>(sent >> (8 * (reg - 0xb8)));
        else assert(false);
      } else if (reg == 8) address = v;
      else if (reg == 9) {
        const auto w = address++;
        window[w] = v;
        if (w == 0xe6) {
          window[w] &= 3;
          if (streaming && (v & 4) && !window[0x30]) {
            if (fault == Fault::StopGate) return LIBUSB_ERROR_IO;
            gate_applied = true;
            // A bus event counted before disable but only delivered after it
            // must not prevent the reader from ever sending the stop command.
            if (fault == Fault::PendingEvent) sent += 12;
            if (fault == Fault::PendingGroup) {
              // The last queued start-split reaches bulk IN only if capture
              // stays enabled while the host services outstanding reads.
              const unsigned char group[] = {
                0xa0,8,0,9,0x8f,0x81,2,24,0,0,0,0,
                0x18,3,0,0,4,0,0x78,5,0x82,0xfe,0,0,
                0x19,4,0,0,3,0,0x69,0x8f,0xa8,0,0,0};
              stream.insert(stream.end(), std::begin(group), std::end(group));
              sent += sizeof(group);
            }
          }
        }
        if (w == 0xed && fault == Fault::BadIo) window[w] ^= 1;
        if (w == 0xe4) window[w] &= 0x7f;
        if (w == 0xeb) {
          groups[window[0xe7]] = window[0xe8] | (window[0xe9] << 8) | (window[0xea] << 16);
        }
        if (w == 0xe2 && (v & 1)) {
          capture_types = window[0x30];
          capture_io = window[0xed];
          streaming = true;
          window[0xe3] = 1;
          if (fault == Fault::Malformed || (fault == Fault::BadFirstOnce && loads == 1))
            stream.assign(6, 0xee);
          else if (fault != Fault::NoStart) {
            if (v == 0x11) stream = {0xe3,0,0,0,4,0,10,2,1,0,0,0};
            else assert(v == 1);
            const unsigned char record[] = {0xa0,8,0,5,0,0,1,12,0,0,0,0,
                                            0x15,1,0,0,3,0,0xa5,0x7f,0x53,0,0,0};
            stream.insert(stream.end(), std::begin(record), std::end(record));
            if (fault == Fault::BadAfterData) stream.insert(stream.end(), 6, 0xee);
          }
          sent = static_cast<unsigned>(stream.size());
        } else if (w == 0xe2 && streaming) {
          if (fault == Fault::PendingGroup)
            assert(gate_applied && stream.empty() && callbacks == 3);
          if (fault == Fault::StopTimeout) return LIBUSB_ERROR_TIMEOUT;
          if (fault != Fault::NoStop) window[0xe3] = 0;
          // A complete event is still in flight at stop.
          if (fault != Fault::MissingTail)
            stream.insert(stream.end(), {0xe3,9,0,0,4,0,5,0,0,0,0,0});
          if (fault != Fault::PendingEvent) sent += 12;
        }
      } else assert(reg == 10 && v == 1);
    }
  } else {
    assert(!size && type == 0x40);
    if (request == 0x73) {
      assert(value == 0xc24f && index == 0x0900);
      assert(pending.empty() && allocations == 0 && claims == 1 && dma_allocations == 0);
      ++loads;
      image_bytes = 0;
      stream.clear();
      streaming = false;
    } else assert(request == 0x78 || request == 0x79 || request == 0x74);
  }
  return size;
}
int LIBUSB_CALL libusb_bulk_transfer(libusb_device_handle*, unsigned char endpoint,
                                     unsigned char*, int length, int* n, unsigned int) {
  if (endpoint == 0x81) { *n = 0; return LIBUSB_ERROR_TIMEOUT; }
  assert(endpoint == 1 && length <= 4096);
  image_bytes += length;
  *n = length;
  return 0;
}
libusb_transfer* LIBUSB_CALL libusb_alloc_transfer(int) {
  ++allocations;
  return static_cast<libusb_transfer*>(std::calloc(1, sizeof(libusb_transfer)));
}
void LIBUSB_CALL libusb_free_transfer(libusb_transfer* t) {
  assert(std::find(pending.begin(), pending.end(), t) == pending.end());
  --allocations; std::free(t);
}
unsigned char* LIBUSB_CALL libusb_dev_mem_alloc(libusb_device_handle*, size_t size) {
  if (!dma_enabled) return nullptr;
  ++dma_allocations; return static_cast<unsigned char*>(std::malloc(size));
}
int LIBUSB_CALL libusb_dev_mem_free(libusb_device_handle*, unsigned char* data, size_t) {
  assert(pending.empty()); --dma_allocations; std::free(data); return 0;
}
int LIBUSB_CALL libusb_submit_transfer(libusb_transfer* t) {
  if (++submit_count == fail_submit) return LIBUSB_ERROR_IO;
  t->status = LIBUSB_TRANSFER_COMPLETED; pending.push_back(t); return 0;
}
int LIBUSB_CALL libusb_cancel_transfer(libusb_transfer* t) { t->status = LIBUSB_TRANSFER_CANCELLED; return 0; }
int LIBUSB_CALL libusb_handle_events_timeout(libusb_context*, timeval*) {
  std::vector<libusb_transfer*> completed;
  for (int i = 0; i < 2 && !pending.empty(); ++i) {
    auto* t = pending.front();
    bool complete = t->status == LIBUSB_TRANSFER_CANCELLED;
    t->actual_length = 0;
    if (!complete && streaming && fault == Fault::Completion) {
      t->status = LIBUSB_TRANSFER_NO_DEVICE; complete = true;
    }
    if (!complete && !stream.empty()) {
      // Split every record, including group headers, across reads.
      t->actual_length = std::min<int>(3, stream.size());
      std::copy_n(stream.begin(), t->actual_length, t->buffer);
      stream.erase(stream.begin(), stream.begin() + t->actual_length); complete = true;
    }
    if (complete) { pending.pop_front(); completed.push_back(t); }
    else break;
  }
  // Completion callbacks can be dispatched in a different order; the stream
  // still belongs to the order in which the reads were submitted.
  for (auto p = completed.rbegin(); p != completed.rend(); ++p) (*p)->callback(*p);
  if (!completed.empty()) return 0;
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return 0;
}
const char* LIBUSB_CALL libusb_error_name(int) { return "injected libusb error"; }
}

int main() {
  using namespace usbpv::native;
  CaptureOptions options;
  options.serial = "TEST";
  options.io_mask = 3;
  options.filters = {{8, 1}, {UPV_NO_ADDR, 5}, {7, UPV_NO_EP}};
  reset();
  dma_enabled = false;
  assert(std::strcmp(list_devices(), "TEST") == 0);
  auto* handle = open_device(options, nullptr, packet, service);
  assert(handle && !failed(handle) && get_monitor_speed(handle) == 0);
  assert(close_device(handle) == 0);
  assert(callbacks == 3 && forced_flushes > 0);
  assert(capture_io == 3 && window[0xe6] == 3);
  assert(capture_types == 0xef && window[0x31] == 0x7d && window[0x32] == 3);
  assert(gate_applied && !window[0x30] && !window[0xed] && !window[0xe3]);
  assert(groups[0] == 0xb0088 && groups[1] == 0xa0280 && groups[2] == 0x90007);
  assert(groups[3] == 0 && groups[7] == 0);
  options.speed = UPV_Cap_Speed_Full;
  options.accept = false;
  options.flags = UPV_FLAG_ALL;
  dma_enabled = true;
  monitor_packet_size = 1024;
  reset();
  handle = open_device(options, nullptr, packet);
  assert(handle && get_monitor_speed(handle) == 1 && close_device(handle) == 0);
  assert(callbacks == 2 && window[0xe4] == 0x45 && window[0xe6] == 1);
  assert(capture_types == 0xff && window[0x31] == 0x7f);
  reset();
  options.fs_pre = true;
  assert(!open_device(options, nullptr, packet) && loads == 0);
  options.speed = UPV_Cap_Speed_Low;
  handle = open_device(options, nullptr, packet);
  assert(handle && close_device(handle) == 0 && window[0xe4] == 0x47);
  options.fs_pre = false;
  reset();
  handle = open_device(options, nullptr, packet);
  assert(handle && close_device(handle) == 0 && window[0xe4] == 0x46);
  options.speed = UPV_Cap_Speed_Full;
  reset(Fault::PendingGroup);
  handle = open_device(options, nullptr, packet);
  assert(handle && close_device(handle) == 0 && callbacks == 4);
  reset(Fault::PendingEvent);
  handle = open_device(options, nullptr, packet);
  assert(handle && close_device(handle) == 0 && callbacks == 2);
  reset(Fault::StopGate);
  handle = open_device(options, nullptr, packet);
  assert(handle && close_device(handle) == -1 && !window[0xe3]);
  for (auto f : {Fault::BadFirstOnce, Fault::ConfigTimeoutOnce}) {
    reset(f);
    handle = open_device(options, nullptr, packet);
    assert(handle && close_device(handle) == 0 && loads == 2 && callbacks == 2);
  }
  reset(Fault::BadAfterData);
  handle = open_device(options, nullptr, packet);
  if (handle) assert(close_device(handle) == -1);
  assert(get_last_error() == -1 && loads == 1 && callbacks == 1);
  for (int at : {1, 5, 32, 33}) {
    reset(Fault::Submit, at);
    handle = open_device(options, nullptr, packet);
    if (handle) assert(close_device(handle) == -1);
    else assert(get_last_error() == -1);
  }
  for (auto f : {Fault::Completion, Fault::Malformed, Fault::ConfigTimeout, Fault::NoStart,
                 Fault::BadVersion, Fault::BadIo, Fault::BadEcho}) {
    reset(f);
    handle = open_device(options, nullptr, packet);
    assert(!handle && get_last_error() == -1);
    if (f == Fault::Malformed || f == Fault::ConfigTimeout) assert(loads == 2 && callbacks == 0);
    if (f == Fault::BadVersion) assert(image_bytes == 0);
  }
  for (auto f : {Fault::NoStop, Fault::StopTimeout, Fault::MissingTail, Fault::FifoDrop, Fault::SdramDrop}) {
    reset(f);
    handle = open_device(options, nullptr, packet);
    assert(handle && close_device(handle) == -1 && loads == 1);
  }
  reset();
  options.io_mask = 4;
  assert(!open_device(options, nullptr, packet));
  assert(!open_device(options, nullptr, nullptr));
  assert(pending.empty() && allocations == 0 && claims == 0 && dma_allocations == 0);
}
