# Native CH56x capture

Capture uses direct WinUSB access on Windows and libusb on Linux. The CLI,
pcapng writer, event sidecar, and bounded writer queue form the application
interface.
Only CH56x sniffers are supported; older FTDI-based sniffers are unsupported.

## Historical SDK crash diagnosis

The bundled x64 `usbpv_lib.dll` uses an unsynchronized `std::list` between its
USB receive and parsing threads. Its semaphore counts available buffers but
does not serialize append/removal. If the consumer removes the last node while
the producer is appending, the producer writes through a freed tail pointer.
The consumer subsequently pops the list sentinel as a data node. Its count
field becomes buffer address `1`.

Controlled scheduling on actual ISO traffic reproduced both failures:

- Read address `1` at DLL RVA `0x28A43` (matching the application-error dialog).
- Write address `0xFFFFFFFFFFFFFFF9` at DLL RVA `0x28A94` when recycling that
  invalid buffer.

The original, unmodified vendor DLL/runtime bundle reproduced the same race;
disabling SOF did not fix it. Ten unforced debugger runs passed, so the
controlled reproduction establishes the mechanism, not natural crash frequency.
Local full dumps, debugger source, disassembly, and the detailed report are
under `diagnostics/artifacts/2026-09-26/vendor-crash/` (ignored because dumps contain process memory).

## Windows transport and error handling

One native reader thread owns an eight-entry ring of 64 KiB WinUSB reads (512 KiB
total transport reserve) and the stream parser. Callbacks copy complete packets into the existing locked,
bounded writer queue. There is no vendor producer/consumer list or vendor
capture thread in this path. The device handle is opened exclusively.
Discovery reads `DeviceInterfaceGUIDs` from present USBPV devices' Windows
hardware keys, with the original vendor interface GUID as a fallback. This
also finds WinUSB installations that register a different GUID, such as Zadig.
Enumeration and serial selection skip individual interfaces that cannot be
opened or identified, so a busy sniffer does not block another available one.
If every probe fails, enumeration reports the first probe error; configuration
and startup failures on the selected sniffer still fail capture.

Start verifies capture enable and waits for a complete v3 record. Stop
blocks new transactions, drains pending bytes, verifies capture disable
and rechecks the byte count. The reader cancels and reaps remaining reads
before freeing buffers or handles. Cancellation alone does not release
buffer ownership; see Microsoft's [CancelIoEx contract](https://learn.microsoft.com/en-us/windows/win32/api/ioapiset/nf-ioapiset-cancelioex).
Windows sets a one-second timeout for bulk image writes. Idle stream reads
remain pending and are polled every 20 ms so idle buses do not lose partial
transfers to periodic read timeouts. While a partial callback batch is pending,
the reader uses a 1 ms wait and publishes that batch on timeout. Complete
records are decoded directly from read buffers; split records use the parser's
fragment buffer. Callback payloads are copied before those read buffers are reused.

Malformed records, transport failures, missing startup data, incomplete drains,
hardware error flags, device overflow, and writer-queue loss cannot produce
a successful final summary. Parser failures are sticky; the parser does not
silently search USB payloads for a plausible new boundary.

## Linux transport

The Linux backend uses a private libusb context and one capture thread. It
claims the bulk interface exclusively, checks the same manufacturer, revision,
serial, and endpoints as Windows, and runs the same FPGA/register sequence.
It never loads the vendor capture engine.

Linux queues 32 asynchronous 16 KiB reads (512 KiB total). Optional
`libusb_dev_mem_alloc` buffers avoid the usbfs completion copy; allocation
failure falls back to ordinary buffers. Completions only mark reads ready.
The reader parses them in submission order and requeues them after callbacks
have copied their payloads. One event dispatch can complete several reads.
During an active SuperSpeed capture, the reader waits 250 microseconds before
an event dispatch when the next read is not yet ready. This groups short USB
completions and reduces Linux kernel wakeup overhead; submitted reads continue
receiving during that interval. USB 2.0 and start/stop handshakes skip this wait.
The interval is a service target, not a hard timing guarantee under scheduling
load. Windows retains eight 64 KiB WinUSB reads and its existing policies.

Stream reads have no transfer timeout. Event waits are bounded to 20 ms,
shortening to 1 ms when a callback batch is pending. Startup and drain
each have a two-second deadline. All submitted reads are cancelled and their
callbacks reaped before freeing transfers, DMA memory, or the USB handle,
including partial startup failures. This follows libusb's
[asynchronous transfer ownership contract](https://libusb.sourceforge.io/api-1.0/group__libusb__asyncio.html).

The `native_linux` CTest suite injects libusb failures without hardware. It
covers partial submissions, disconnect completions, malformed streams,
version or readback errors, missing data, split records, reordered completions,
DMA and fallback buffers, and cleanup ownership. See the
[Linux load measurements](../reports/2026-09-27/linux-native.md) for hardware
validation and the limits of the tuning results.

## V3 control protocol

Both transports use [the shared controller](../../src/usbpv_v3.cpp). Discovery
checks VID/PID `16c0:05dc`, manufacturer `tusb.org`, product `USB Packet Viewer`,
revision high byte `17`, and bulk endpoints OUT `01` and IN `81`. The legacy
WinUSB GUID is `{1D4B2365-4749-48EA-B38A-7C6FDDDD7E26}`.

The following request and register values are hexadecimal. These operations
were observed on serial `R9GF6P0`, revision `1701`, with the supplied v3 tool.

| Operation | Encoding |
| --- | --- |
| Verify application version | Control `C0 75`, index 1, four bytes `D4 09 12 1A` |
| Stop FIFO | Control `40 78` |
| Prepare FPGA configuration | Control `40 79` value 2, then `40 73` value `C24F`, index `0900` for this image |
| Send volatile image | Bulk OUT in 4096-byte chunks with a final short chunk |
| Poll FPGA ready | Control `C0 75`, index 0, two bytes, low nibble 3 |
| Start application | Control `40 74`, wait 200 ms, then `40 79` value 1 |
| Register writes | Control `40 7C`, value 0, address and value pairs |
| Register reads | Control `40 7C`, value 1, pairs of address with bit 7 set and zero, then `C0 7C` value 0 with matching address echoes |

Register `08` selects a window address, `09` accesses data and `0A=01` enables
auto-increment. Verify board ID `55`, magic `A5`, window `5A A5 02`, and
capture module `43 02` before configuration. The FIFO is stopped and the
capture engine reset before programming the following window registers.

| Window | Meaning |
| --- | --- |
| `E2` | Stop `00`, reset `0E`, start fixed `01` or auto `11` |
| `E3` | Capture enable readback in bit 0 |
| `E4/E5` | Fixed PHY high/full/low/fs_pre `48/45/46/47`, write with bit 7 set and poll status before readback |
| `30/31/32` | Transaction type, response and status masks, default `EF/7D/03` |
| `E6` | Filter enable bit 0, keep matches bit 1, apply bit 2 |
| `E7`, `E8..EB` | Group index 0..7, then little-endian condition word |
| `ED` | IO0 and IO1 input edge enables in bits 0 and 1 |

A condition word stores the address in bits 0..6 and endpoint in 7..10.
Bits 16 and 17 enable each comparison. Bit 19 enables the group. Conditions
within a group are ANDed and groups are ORed. Without address filters, drop
mode with empty groups still applies the global SOF and NAK masks.
For a split IN, the type mask must include both SPLIT (bit 7) and IN
(bit 0). Address and endpoint conditions match the inner token.
See the [hub filter tests](../reports/2026-12-17/hub-split.md).

For `fs_pre`, write `C7` to `E4`, wait for `E5 & 7 == 2` and verify
`E4 == 47`. The output contains low-speed packets in individual `A0`
groups. The full-speed PRE itself appears only in a separate full-speed
capture. To preserve responses the CLI leaves all endpoint groups empty
and enables NAKs in hardware. The [host filter](../../src/usbpv_pre.hpp)
holds up to a token and a DATA packet until the handshake. Another token,
a gap of at least one millisecond or capture end releases a partial
exchange. IO edges pass through independently.

After flushing stale input, restart the FIFO with `40 79` value 1 and queue
bulk reads before enabling capture. Only stream bytes appear on bulk IN.
On stop, both backends clear window `30`, apply the current filter mode
through `E6` and clear `ED` in one batch. Keep bulk reads active until
the received byte count matches registers `38..3B` modulo 2^32. Disable
capture at that point, or after 250 ms if bus events keep the reader busy.
Check the byte count again after disable to include any final records,
then verify FIFO drops at `44..47` and SDRAM drops at window `F9..FC`.
The drain has a two-second deadline. A timeout, hardware loss or incomplete
record fails the capture.

## V3 capture stream

All multi-byte fields are little-endian. Every packet and event has a
six-byte header containing the tag, 24-bit ticks and 16-bit payload length.
The header plus payload is padded to a multiple of four bytes. Padding
is excluded from the raw USB output. Transfer boundaries can occur anywhere.

| Tag | Payload or layout |
| --- | --- |
| `A0` | 12-byte transaction header starting with `A0 08 00`. Byte 6 gives packet count 1..7 and bytes 7..8 give total padded packet bytes |
| Packet inside transaction | Low six tag bits identify packet type. Bits 6 and 7 flag CRC and PID errors. The payload includes the USB PID, data and CRC |
| `E1` | Eight bytes including a 56-bit clock anchor, normally every 100 ms |
| `E2` | 56-bit clock, then IO levels in bits 0..1 and changed flags in bits 2..3 |
| `E3` | Event ID, phase, 16-bit auxiliary value. Speed ID 10 uses the low nibble for old and new two-bit speed codes |
| `E4` | Overflow reason, 24-bit lost count and four gap diagnostic bytes |
| `E5` | Drop flags, reserved byte, 32-bit lost packet count and two reserved bytes |

Validate the entire transaction before emitting any packet. A control timeout
during configuration or an invalid first record triggers one complete close
and reconfiguration. Once a record has been decoded, never skip bytes or
restart to hide a stream error.

The auto PHY starts at high speed (0). On an already running high-speed
link the first record can be a transaction or an IO edge, with no speed
announcement. A speed event selects high (0), full (1) or low (2) for the
next packets. The decoder tracks changes even while callbacks are being
flushed. In auto mode the codes also select pcapng interface IDs. For
fixed speeds the requested
speed initializes the decoder and the output uses one interface.

The hardware clock runs at 60 MHz. A short timestamp is extended using the
nearest 24-bit epoch relative to the preceding timed record. Full clock
anchors preserve gaps across wraps. The first timed record anchors the
stream to host time, including USB latency. Untimed loss reports reuse the
previous timestamp or host time before the first timed record. Sync records
alone do not generate callbacks or postpone an idle timeout.

## FPGA image provenance

The v3 Windows CLI supplied in `3/` reports version 0.1.4 and bundles MCU
version `2026.12.09.212`. The 639,567-byte [capture image](../../vendor/v3/capture.bin)
is the concatenated bulk OUT data from its volatile FPGA load. Two separate
loads on the same board produced the same hash. To verify the image, trace
only the sniffer's monitor address during a v3 capture-image reload and
concatenate endpoint `01` payloads between requests `73` and `74`, excluding
transfer headers and completions.

- Vendor `usbpv3-cli.exe` SHA-256 `a4294df733b2fb805f83b6b4f246530bda9567407e5b9be9244f04d98c2c055b`
- Image SHA-256 `2f695e3cd5277b5a625fe56dac48e7ca736a8fed8eb28be083bc8700fb87e562`

`tools/embed-fpga.cmake` checks the image digest and generates a build-only
header. The executable contains no MCU flashing code. The vendor
redistribution caveat applies. Linux uses the system libusb runtime.

## Validation

CTest covers split and malformed transactions, packet sizes, padding,
clock wraps, bus and IO events, and loss handling. The replay test runs the
CLI against synthetic input and checks triggered output and mixed-speed
pcapng interfaces. Linux adds mocked libusb faults and register checks.

With ongoing SOF traffic the opt-in hardware runner checks sustained capture,
rapid restarts, filtering, shutdown and output-open recovery. It also checks
CRC, PID, timestamp order and interface counts using TShark. Choose a new
output directory for every run.

```powershell
python tests/hardware_native.py --exe build/Release/usbpv_capture.exe --output build/soak --speed auto --io 3
```

### V3 hardware checks on 2026-12-17

The WinUSB run on `R9GF6P0` with `--speed auto --io 3` passed 59 captures
and saved 101,364 full-speed packets. TShark checked all five 20-second
SOF runs for interface selection, timestamp order and CRC/PID errors.
Fixed full-speed capture and wildcard accept/drop filters were also checked.

An earlier run recorded four IO1 transitions with no loss. A separate burst
of 9,690 IO records produced 22 FPGA overflow reports with reason bit 2 and
1,924 lost events. The CLI marked that run incomplete, with zero host queue
drops. IO timestamps agreed with the 60 MHz clock to within one nanosecond.
The libusb transport and fault tests ran on Windows using MinGW. These
checks do not establish v3 throughput on a Linux host.

#### NanoCH32V305 USBHS and IO

The test ran a RAM-only TinyUSB generic HID device on the NanoCH32V305
USBHS port. The three builds selected high, full and low speed on the same
controller. The low-speed build used eight-byte EP0 and HID reports. Each
50 ms step changed one pin, cycling PC1:PC0 through 00, 01, 11 and 10.
Reports contained the bytes `55 50 56 33`, a 16-bit little-endian sequence
number, the two GPIO levels and `A5`. Matching reports to IO events showed
PC0 connected to IO1 and PC1 to IO0 on this bench.

At each speed, wait for the HID device to enumerate, then check rising,
falling and either-edge triggers on each input with `--speed auto`. Verify
the first saved edge and check that all packet timestamps follow it.
Compare the levels with the matching HID report, and verify a fixed-speed
capture separately. The first high-speed IO/IN/DATA0/ACK sequence is in
`tests/protocol_test.cpp` as a regression fixture.

The final WinUSB run passed all 64 captures, including 18 auto triggers,
six fixed full-speed triggers, four fixed-speed reference captures and
36 rapid restarts. TShark verified interface selection, timestamp order
and CRC/PID checks for 29,350 packets (22,472 high, 6,272 full, 606 low).
The summaries recorded 682 IO events, zero drops and zero speed mismatches.
The libusb backend also passed a high-speed IO0 rising-edge test on Windows.

Some captures during re-enumeration contained invalid PIDs and correctly
returned incomplete. On this setup the supplied v3 CLI recorded 1,243
incomplete IN polls and two malformed DATA1 packets during eight seconds
of steady full-speed traffic in auto mode. Both malformed packets showed
the [same 21-bit offset](../reports/2026-12-17/usbpv-v3-auto-fs.md).
With the same device and filters, another eight seconds at fixed full
speed returned 160 data packets and no PID errors or missing responses.
Use `--speed full` for that workload.

## Historical pre-v3 results

Hardware results on 2026-09-26, serial `R9GF6P0`, ongoing RT1064 high-speed
ISO audio traffic:

| Check | Result |
| --- | --- |
| Five 20-second SOF captures, 50 rapid restarts, idle and packet-count exits | 57 successful captures, 2,994,182 packets |
| Final integration suite including output-open failure recovery, exclusive access, and stop-file exit on an idle bus | 10 successful captures, 85,181 packets; expected errors returned cleanly |
| Independent TShark decode of all six sustained suite captures | No CRC/PID errors or backwards timestamps |
| Final sustained capture ISO cadence | 24,238 SOFs, 124,983..125,000 ns spacing; all 24,236 consecutive OUT7 intervals advance exactly one microframe |
| Five-second capture under the external debugger | 196,736 packets; exit 0; module log contains no vendor capture DLL/runtime |
| MinGW GCC and MSVC x64 Release builds | Both built without warnings and passed parser CTest |
| Native install | Executable only in `bin`; no vendor DLL deployment needed |

All successful hardware summaries reported zero device overflows, writer-queue
drops, invalid packets, and speed mismatches. Local captures/results are in
`diagnostics/artifacts/2026-09-26/native/soak`, `diagnostics/artifacts/2026-09-26/native/final-validation`, and
`diagnostics/artifacts/2026-09-26/native/final-debug.*`. The diagnostic build in `build/usbpv_capture.exe`
uses `native-winusb` by default, including when old vendor DLLs remain beside it.

Physical low/full-speed capture, cable-removal faults, and older CH56x
revisions require further hardware coverage. SuperSpeed monitor load has since
been tested on both platforms; see the [Linux write/read and burst results](../reports/2026-09-27/linux-native.md). Passing
an ISO soak is not a maximum-throughput guarantee.

Subsequent [USB storage stress testing with NAKs enabled](../reports/2026-09-26/usb-storage-load.md)
over a SuperSpeed monitor connection sustained about 0.88 million recorded
packets/s without crashes, but reported application queue drops with both
16,384- and 65,536-packet queues. Follow-up profiling traced these losses to
synchronous file-write stalls. The [buffered-output fix and validation](../reports/2026-09-26/capture-bottleneck.md#implemented-fix-and-validation)
repeated that load without drops, including three injected 151..161 ms output
stalls. Consult the capture's completeness counters for every run.
