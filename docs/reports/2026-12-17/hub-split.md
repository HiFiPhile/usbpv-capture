# USBPV v3 upstream hub capture and filter checks

**2026-12-17 · Windows · CH56x R9GF6P0 · MCU 2026.12.09.212**

All 28 WinUSB captures passed. The v3 address and endpoint filters matched
the **downstream token** inside each split transaction. Use `--accept 15:1`
for the HID device in this setup. Add `--include-nak` for a short capture
when checking start-split and complete-split pairs.

## Setup and packet checks

The sniffer monitored the high-speed link between the host and a
`05e3:0610` hub at address 5. A NanoCH32V305 on port 2 ran a RAM-only
TinyUSB HID test on its USBHS controller at address 15, interrupt IN EP1.
The low-speed and full-speed builds sent numbered eight-byte reports
every 50 ms. The original high-speed serial and storage demo generated
ordinary high-speed transfers and was restored by reset after testing.

With `--speed auto`, all packets stayed on the high-speed interface.
TShark decoded SPLIT PID `0x78`, hub 5, port 2, endpoint type 3, with
S=1 for low speed and S=0 for full speed. Each start-split was followed
by IN 15:1. The corresponding complete-split arrived about 253 µs later,
followed by IN 15:1 and DATA0, DATA1 or NAK. Direct IN 5:1 polls were hub
status requests.

| Downstream speed | Runs | Packets | Start-splits | Complete-splits | HID reports | Split NAKs | Direct hub polls |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Low | 14 | 4,578 | 622 | 556 | 101 | 455 | 833 |
| Full | 14 | 13,092 | 2,474 | 2,164 | 99 | 2,065 | 826 |

Each trace passed checks for timestamp order, PID, CRC, packet structure,
and report sequence and GPIO values. All summaries reported zero loss
and zero speed mismatches. The totals include two default captures where
the NAK filter removed complete-splits. With NAKs enabled, only the
capture boundaries cut across pairs.

## Reproduce the filter checks

Wait for the HID device to enumerate. Substitute its current address
and use the hub's address for the hub-only check. Keep SOF disabled.

```powershell
.\build\Release\usbpv_capture.exe capture --speed auto --duration 0.49 --include-nak `
  --accept 15:1 --output split.pcapng
```

Run each case at both speeds. The two unfiltered controls bracket the
other tests. The controls and default capture ran for 0.65 s each.

| Filter settings | Observed traffic |
| --- | --- |
| No address filter, NAK enabled, before and after | Split IN and direct hub polls |
| Defaults, NAK disabled | Start-splits and data-bearing complete-splits |
| `--accept 15:1`, `--accept "15:*"` or `--drop 5:1` | Split IN only |
| `--accept 5:1` or `--drop 15:1` | Direct hub polls only |
| `--accept "*:1"` or `--accept 5:1 --accept 15:1` | Both devices |
| Seven accepts for 15:2 through 15:8, then 15:1 | Split IN through the eighth slot |
| `--accept 15:2`, `--accept 127:1` or `--drop "*:*"` | No packets |

For `--accept 15:1`, the low-speed trace had 62 starts and 62 completes
(10 reports and 52 NAKs). The full-speed trace began with a complete-split
and had 247 starts and 248 completes (10 reports and 238 NAKs). A separate
libusb run on Windows at full speed had 280 starts and 280 completes.

## Vendor filter cross-check

With vendor CLI 0.1.4 in keep mode for 15:1, type mask `0x01` (IN) or
`0x80` (SPLIT) alone returned no transactions at either speed. Combining
the two as `0x81` returned 119 low-speed and 495 full-speed transactions
in separate runs. The native default type mask `0xEF` includes both bits.
Response mask `0x7D` excluded NAKs, `0x02` kept only NAKs and `--len-nz`
kept only data-bearing completions.

The vendor CLI marks these interrupt start-splits as `incomplete=true`
with response `NONE`. At full speed, status mask `0x00` or response mask
`0x77` excluded them. One repeat timed out during a vendor register read.
A fresh vendor service session captured 490 and 488 transactions on the
two repeat checks. These vendor runs are separate from the 28 native tests.

## Stopping during low-speed enumeration

During a dense burst of complete-split NYET retries, disabling capture
immediately could leave the host short of the FPGA byte count. One
diagnostic run received 48,943,908 of 48,946,944 bytes and timed out
with no hardware drops reported.

The reader now blocks new transactions and IO edges, services pending
reads, disables capture and verifies the final byte count again. Two
captures stopped during enumeration with 3,623,882 and 6,242,995 packets.
Both passed timestamp, PID and CRC checks with no reported loss. The
six-second trace contained 1,994,109 NYET responses to complete-splits.
These bursts cover capture shutdown during retries. The steady-state HID
checks above ran after enumeration finished.
