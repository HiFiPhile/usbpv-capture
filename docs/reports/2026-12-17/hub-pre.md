# Low-speed traffic on the upstream side of a full-speed hub

**2026-12-17 · Windows · USBPV CH56x R9GF6P0 · MCU 2026.12.09.212**

The sniffer can show both parts of a PRE exchange in **separate captures**.
Select `--speed full` for the PRE markers and `--speed fs_pre` to see the
low-speed packets that follow them. The FPGA supplies one view at a time.

## Setup

The host saw a `05e3:0610` hub at address 5 running at 12 Mb/s. On port 2
the NanoCH32V305 ran a RAM-only TinyUSB HID device (`cafe:4d39`, address 15)
at 1.5 Mb/s. The sniffer monitored the upstream port. The device sent a
numbered eight-byte report on interrupt IN endpoint 1 every 50 ms, changing
PC0 or PC1 for each report. PC0 fed IO1 and PC1 fed IO0.

## Results

All 17 final steady-state captures exited zero with no reported loss,
invalid packets or speed mismatches. These included one libusb capture
on Windows. All 259 complete interrupt reports matched the simultaneous
host HID reads in order. The GPIO levels agreed with the report payloads.

| Trace | Observation |
| --- | --- |
| `preambles-final.pcapng` | Fixed full speed, 1.6 s. 234 PRE markers including 32 close pairs. |
| `markers-auto-final.pcapng` | Auto locked to full speed, 1 s. 149 PRE markers including 21 close pairs. |
| `accept-nak-final.pcapng` | `fs_pre --accept 15:1 --include-nak`, 1.75 s. 220 IN tokens, 185 NAKs, 35 data packets and 35 ACKs. |
| `accept-final.pcapng` | `fs_pre --accept 15:1 --trigger-io 0:rising`, 2.5 s. 51 reports with ACKs, no NAKs and one final IN at the stop boundary. |
| `control-final.pcapng` | `fs_pre --accept 15:0`, 0.85 s. 186 packets across ten GET_DESCRIPTOR requests. |

In the NAK-inclusive capture, frames 5–7 show a complete exchange.

| Relative time | Packet | Raw bytes including PID and CRC where present |
| ---: | --- | --- |
| 0 µs | IN 15:1 | `69 8f a8` |
| 26.667 µs | DATA1 | `4b 55 50 56 33 6e 0b 03 a5 8f 61` |
| 95.333 µs | ACK | `d2` |

The full-speed trace shows one PRE roughly every 8 ms and a second PRE
about 97 µs later on polls with data. Wireshark labels the marker PRE/ERR.
The low-speed view stores the packets on link type 293. It contains no
synthetic PRE packets.

## Filtering and interpretation

In a separate vendor CLI 0.1.4 run, the hardware keep filter for 15:1
returned 183 IN tokens and zero payloads while the host was receiving
numbered HID reports. An unfiltered vendor run returned 28 data packets.
The raw stream put each packet in its own transaction group. The native
CLI therefore applies address, endpoint and NAK filters on the host for
`fs_pre`. Wildcards, a match in slot eight, multiple filters, an unrelated
address, an unrelated endpoint, and matching and nonmatching drop rules
all gave the expected results.

An unfiltered trace can begin on the ACK of a poll already in progress.
TShark also marked the first eight-byte fragment of each string descriptor
as malformed in the control trace. Its dissection stopped after one
fragment. The packet CRCs passed and independent reassembly of all ten
strings verified the length and contents.

## Separate enumeration stress test

Two reset and enumeration captures exited 7 with two invalid packets each.
In the second run, the raw monitor stream contained packet tag `80` (PID
error) with bytes `02 98 06 00 e1` and `00 d3 00 20` amid repeated IN 0:0
and NAK packets. The errors were present before native parsing. Their
origin on the wire or in the receiver remains unresolved. Neither run
is included in the 17 passing captures.

The vendor CLI did not provide a usable independent enumeration trace.
Its hardware counters advanced but its export was empty. After the stream
stalled, level 3 recovery restored the sniffer. The final tests above ran
after recovery. Resetting the Nano restored its original serial and storage
firmware with the hub still at full speed.
