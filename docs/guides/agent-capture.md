# USBPV agent capture

`usbpv_capture` is a bounded, automation-oriented USBPV capture program.
It writes USB link-layer packets to pcapng and writes bus events plus a final
summary to JSON files. Wireshark and TShark understand the speed-specific raw
USB link types used in the pcapng file.

## Build

Windows, from a Visual Studio developer shell or a MinGW environment:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

For MinGW, configure with `-G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release`
and use `build/usbpv_capture.exe` as the executable path.

Linux (libusb 1.0.21 or newer):

```sh
sudo apt-get install build-essential cmake pkg-config libusb-1.0-0-dev
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux -j
```

The native backend talks directly to CH56x sniffers through WinUSB on Windows
and libusb on Linux. Both implement FPGA setup, register commands, stream
framing, filters, and timestamps without loading the vendor capture runtime.
Ready/summary JSON identifies them as `native-winusb` and `native-libusb`.

Capture supports only CH56x sniffers; older FTDI sniffers are unsupported.
Installation contains only the capture executable.
See [native protocol details](../reference/native-protocol.md).

### V3 firmware

Both platforms require a USB Packet Viewer with `bcdDevice` in the `0x17xx`
range and MCU firmware `2026.12.09.212`. Native capture verifies the version
before loading the bundled volatile FPGA image. A different MCU version
stops capture before configuration. No firmware is flashed automatically.

Use the supplied v3 vendor tool's `usbpv3-cli list` to check the MCU. If it
reports `upgrade_required`, use its documented `firmware upgrade --serial SN`
command for the selected board with capture stopped and stable power. A newer
board needs matching capture software. Once done, stop the vendor service
with `usbpv3-cli service stop` to release its exclusive device handle before
running `usbpv_capture`. The native executable runs independently of that service.

### Linux USB permissions

Install the system libusb runtime (`libusb-1.0-0` on Debian/Ubuntu). The capture
user needs read/write access to the sniffer's `/dev/bus/usb` node. For desktop
sessions using systemd-logind, an administrator can install this rule in
`/etc/udev/rules.d/70-usbpv.rules`, reload udev rules, and reconnect the sniffer:

```udev
SUBSYSTEM=="usb", ATTR{idVendor}=="16c0", ATTR{idProduct}=="05dc", ATTR{manufacturer}=="tusb.org", TAG+="uaccess"
```

For headless operation, grant access to a dedicated group using local udev
policy. The backend claims the USB interface exclusively and does not detach
kernel drivers or change the active USB configuration. A busy or inaccessible
sniffer returns a JSON error.

## Agent workflow

Run from the repository root. The Windows examples use a Visual Studio build;
with MinGW, use `build/usbpv_capture.exe` without the `Release` directory.
The Windows capture interface must use the WinUSB driver.

List sniffers and capture high-speed traffic for 20 seconds on Linux:

```sh
mkdir -p captures
./build-linux/usbpv_capture list
./build-linux/usbpv_capture capture --speed high --duration 20 --output captures/run.pcapng
```

Or on Windows:

```powershell
New-Item -ItemType Directory -Force captures | Out-Null
.\build\Release\usbpv_capture.exe list
.\build\Release\usbpv_capture.exe capture --speed high --duration 20 --output captures\run.pcapng
```

One available sniffer is selected automatically. With multiple devices, pass
`--serial SN` using a serial returned by `list`. Supply `--speed auto` to
follow hardware speed changes, or choose `low`, `full`, or `high` for a fixed
bus. Use `fs_pre` to decode low-speed packets on the upstream side of a
full-speed hub. The monitor link to the capture computer has its own speed.

Auto captures declare three pcapng interfaces. High, full and low packets
use interface IDs 0, 1 and 2 respectively. Fixed captures use a single
interface. Ready and summary JSON distinguish requested `speed` from
`current_speed`, the decoded packet speed. Auto mode starts at high speed
and follows speed changes. An active high-speed bus can produce packets
without a speed event. Confirm bus activity using the summary fields
`high_packets`, `full_packets` and `low_packets`, which count saved packets.
The parser tracks speed through the startup flush. Later speed changes
appear in the events file with `previous_speed` and `speed`. Packets with
unknown speed or a mismatch in fixed mode count as capture loss.

For a known full-speed bus, use `--speed full` if auto mode shows
`rxerror` events, invalid packets, or IN tokens without responses. The
[NanoCH32V305 checks](../reference/native-protocol.md#nanoch32v305-usbhs-and-io)
reproduced this behavior with the supplied v3 CLI.

Output directories must already exist. Use a fresh basename for each capture;
the pcapng, events, summary, ready, and stop paths must be distinct and must
not already exist.

Coordinate an external test with files on Linux:

```sh
./build-linux/usbpv_capture capture --speed high --duration 0 \
  --ready-file capture.ready --stop-file capture.stop --output captures/coordinated.pcapng
```

Or on Windows:

```powershell
.\build\Release\usbpv_capture.exe capture --speed high --duration 0 `
  --ready-file capture.ready --stop-file capture.stop --output captures\coordinated.pcapng
```

Wait until `capture.ready` exists before starting the device test. Create
`capture.stop` when the test finishes. Both control paths must not already
exist. Create the stop file with `touch capture.stop` on Linux or
`New-Item -ItemType File capture.stop` in PowerShell. Wait for the capture
process to exit and inspect its summary before using the capture.
The program also accepts Ctrl+C.

Status lines on stdout are JSON objects (`help` prints plain text). For an
output path `FILE`, the final summary is also written to `FILE.summary.json`;
bus events, IO edges, and loss reports go to `FILE.events.jsonl`. Diagnostics go to stderr.
A successful capture exits zero and reports `complete: true`; detected loss
or errors produce a nonzero exit. Failures before capture starts may emit only
an error object and no summary file. Treat `ready` as permission to begin the
test workload, not proof that the eventual capture completed successfully.

The default duration is 30 seconds. `--duration 0` disables that limit;
`--max-packets N`, `--idle-timeout SEC`, a stop file, or Ctrl+C can still stop
capture. Packet-count stopping is checked asynchronously, so the final count
can exceed the requested threshold. Idle timeout measures callback activity,
including bus and IO events. Periodic hardware clock sync does not count
as activity.

## IO edges and triggering

Use `--io 1` for IO0, `--io 2` for IO1, or `--io 3` for both. The default
mask is zero. Each enabled input transition creates an `io_event` in the
events file, independent of USB transaction filters. Inputs have no debounce.
The `levels` and `changed` arrays are ordered IO0, IO1. A changed input at
level 1 rose, and one at level 0 fell. `ticks` is the 56-bit hardware clock
at 60 MHz. Use `seconds` and `nanoseconds` to correlate with the pcapng.

```sh
usbpv_capture capture --speed auto --io 3 --trigger-io 1:falling --duration 10 --output captures/edge.pcapng
```

`--trigger-io N:EDGE` automatically enables channel 0 or 1 in addition to
the requested IO mask. Choose `rising`, `falling`, or `any`. The FPGA reports
edges and the host starts saving at the first matching record after startup
flushing. The trigger event itself is saved. The ready signal means the
trigger is armed. Duration includes the wait, so start the signal after
ready and allow enough time for the traffic of interest. Without a matching
edge the command exits nonzero with `trigger_not_seen`. The summary reports
`io_mask`, `io_events`, `trigger_io`, `triggered` and the number of skipped
callbacks in `before_trigger`. Loss reports remain visible while armed.

Short bursts of rapid edges can overflow the FPGA event queue. In an
overflow record, `reason` bit 2 indicates merged events. `device_overflows`
counts reports and `device_lost_events` sums their lost counts. Separate
`dropped_reports` and `device_dropped_packets` counters cover discarded USB
transaction groups. Either kind of report makes the capture incomplete.
Enable only the channels you need when the other input is noisy.

## Buffering and platform tuning

Packet processing encodes pcapng into a fixed pool of 32 one-MiB buffers.
See the [data-flow diagram](../reference/capture-data-flow.md) for all buffer
sizes and thread boundaries.
A separate worker writes those buffers to disk; bus-event JSONL has its own
256 KiB pool and worker. Periodic flush requests are asynchronous and ordered.
Shutdown drains pending output and checks final flush/close errors before
reporting success. Sustained slow storage can exhaust either pool; this is an
explicit output failure, with a nonzero exit and `complete: false`.

Ready JSON includes `output_buffer_bytes` (33,554,432 for pcapng). Final summary
JSON includes `output_pending_peak_bytes`, the maximum published pcapng bytes
waiting for or inside a file write; it excludes the partially filled producer
buffer. These buffers absorb temporary stalls but cannot guarantee lossless
capture through arbitrarily long I/O delays; shutdown still waits for
outstanding file I/O.

The native reader stages up to 256 validated packets (about 516 KiB) before
inserting them into the bounded packet queue with one lock operation. A
partial batch can span USB transfers, with a 1 ms publication target. A full
batch publishes immediately; idle waits, stop, and reader errors flush the
tail. OS scheduling can delay publication beyond this target. Total
callback count and host-side activity time update at each transfer; successful
packet counters update when publishing. Captured USB timestamps are unchanged.
See the [CPU follow-up measurements](../reports/2026-09-27/cpu-optimization.md).

Linux additionally waits for a 250-microsecond target interval before handling
USB completions when the next read is incomplete during active SuperSpeed
monitor capture. USB 2.0 monitor links and start/stop handshakes skip this wait.
Windows retains its existing WinUSB policy. See the
[matched write/read workload and burst tests](../reports/2026-09-27/linux-native.md)
for CPU comparisons and the limits of the measured burst margin. The reported
8 MB device FIFO is separate from host buffers; its capacity alone cannot
guarantee lossless capture during a NAK storm.

## Packet filters and NAK capture

The default CLI mask `0xEB` maps to v3 transaction masks that exclude SOF
and NAK. Use `--include-sof` when
frame timing is relevant. Use `--include-nak` only for a short, tightly
filtered capture, for example:

```powershell
.\build\Release\usbpv_capture.exe capture --speed high --duration 2 --include-nak `
  --accept 5:2 --output nak-debug.pcapng
```

NAKs can overwhelm the sniffer. The program drains callbacks for 250 ms by
default before declaring itself ready. Change this with `--flush-ms`. If a
configuration control transfer times out or the first stream record is
malformed, the program warns on stderr and reopens the sniffer once before
readiness. A second failure ends startup. If the problem persists, reconnect
or power-cycle the sniffer. After the first valid record, any framing failure
ends the capture. Queue loss, oversized/corrupt callbacks, device
overflow events, malformed native stream records, USB transport failures,
and file write failures make the command return nonzero. Native shutdown
blocks new transactions and IO edges, drains pending data, disables capture,
and checks the byte count and hardware loss counters before releasing buffers.

Run `usbpv_capture help` for all options. Address filters accept USB addresses
0..127, endpoints 0..15, and `*` as a wildcard. Quote wildcard filters in the
shell, for example `--accept "5:*"`. Up to eight `--accept` or eight `--drop`
pairs are supported. Choose one mode per capture. The FPGA applies these
filters in every mode except `fs_pre`.

### Low-speed traffic behind a full-speed hub

The v3 receiver provides two separate views of the upstream wire. Use
`full` to see the PRE PID (`0x3c`, shown as PRE/ERR in Wireshark). Use
`fs_pre` to decode the following low-speed packets. Only the latter view
shows the low-speed tokens, payloads and handshakes. Use `low` on a
direct low-speed link.

```powershell
.\build\Release\usbpv_capture.exe capture --speed full --duration 1 --output markers.pcapng
.\build\Release\usbpv_capture.exe capture --speed fs_pre --duration 1 --include-nak `
  --accept 15:1 --output low-speed.pcapng
```

Replace `15:1` with the downstream address and endpoint. Omit the address
filter when looking for PRE itself because the marker has no address.
The `fs_pre` pcapng uses the low-speed link type. The summary records
`"speed":"fs_pre"`, `"current_speed":"low"` and `low_packets`.

In `fs_pre` mode the FPGA sends separate records for the token, data and
handshake. The CLI applies address, endpoint and NAK filters on the host
to keep responses with their tokens. This does not reduce monitor traffic.
With an address or endpoint filter, a response at the start without a
matching token is excluded. A final token may be visible if the capture
ends before the handshake. See the [PRE hardware checks](../reports/2026-12-17/hub-pre.md).

### Split transactions on a hub's upstream port

On the high-speed side of a hub, use `--speed auto` or `--speed high` even
when the downstream device runs at full or low speed. For split transactions,
filter on the **downstream device address and endpoint** in the inner token.
For example, to see both halves of interrupt IN polls for device 15, EP1,
including polls with no data, run a short capture with NAKs enabled.

```powershell
.\build\Release\usbpv_capture.exe capture --speed auto --duration 0.5 --include-nak `
  --accept 15:1 --output split.pcapng
```

Replace `15:1` with the current address and endpoint. Filtering on the hub's
own address selects its own transfers. In Wireshark, `usbll.pid == 0x78`
shows SPLIT tokens. Inspect `usbll.split_sc` for start (0) or complete (1)
and clear the display filter to see the inner tokens and responses.
The default NAK filter can hide a complete-split and leave its start-split
visible. See the [upstream capture results](../reports/2026-12-17/hub-split.md).
