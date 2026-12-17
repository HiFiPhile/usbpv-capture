# USBPV v3 auto mode intermittently misdecodes full-speed HID DATA1 packets

**2026-12-17 · Windows 10 Pro 22H2 (19045.7807) · usbpv3-cli 0.1.4**

On an already enumerated 12 Mb/s bus, the vendor CLI recorded two expected
DATA1 packets as nine-byte `OTHER` packets with `pid_err=true`. Each was
followed by a separate ACK. Both malformed packets match the trailing
67 bits of the expected packet, starting 21 bits late and extending
through the CRC. Fixed `--speed fs` captured a continuous sequence on
the same connection.

**Could you check full-speed receive alignment and transaction grouping in
auto mode?** In particular, please check why the packet timestamp starts
105–110 ticks later than usual while ACK timing stays normal.

## Reproduction

- USBPV CH56x `R9GF6P0`, revision `1701`, MCU `2026.12.09.212`, logic
  `0x03`, capture module `4302`. SuperSpeed monitor link.
- NanoCH32V305 USBHS port forced to **full speed** with TinyUSB
  `TUSB_SPEED_FULL`. Generic HID interrupt IN, address 5 in this trace,
  EP `0x81`, 8-byte reports, 2 ms polling interval.
- Every 50 ms the fixture changes one GPIO and queues
  `55 50 56 33 <counter_lo> <counter_hi> <pins> A5`. For counter `n`,
  `pins = (n & 3) ^ ((n >> 1) & 1)`. PC0 connects to IO1 and PC1 to IO0.
- Keep the target running between captures. The filter excludes SOF and
  NAK and retains NONE and error records. Only the sniffer speed setting
  changes. Both exports come directly from the vendor CLI.

Run in PowerShell with the sniffer idle. Substitute your serial and an
unused service port. Use a fresh cache with no `USBPV_CACHE_DIR` override.

```powershell
$cli = ".\usbpv3-cli.exe"
$sn = "R9GF6P0"
$dir = Join-Path $env:TEMP ("usbpv-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $dir | Out-Null
$opts = @("--json", "--port", "19468", "--data-dir", $dir)
& $cli @opts status --serial $sn
& $cli @opts recover --serial $sn --level 2
& $cli @opts filter hardware --enable --mode drop --resp-mask 125 --type-mask 239 --stat-mask 3
foreach ($speed in "auto","fs") {
  & $cli @opts capture start --serial $sn --speed $speed --io 3
  Start-Sleep -Seconds 8
  & $cli @opts capture stop
  & $cli @opts export --format jsonl --dest (Join-Path $dir "$speed.jsonl")
}
& $cli @opts service stop
```

The second export includes the first capture. Compare only the newly
appended rows for fixed speed. Repeat the pair if necessary, as the PID
errors are intermittent.

## Expected and observed results

Both modes should preserve the HID sequence and group each successful
poll as IN, DATA0/1 and ACK. Filtered NAK polls should behave consistently.

| Vendor export, approximately 8 seconds per mode | Auto | Fixed FS |
| --- | ---: | ---: |
| Sequence numbers in the combined export | 1–1647 | 1648–2047 |
| IO events | 161 | 160 |
| Complete IN + DATA + ACK transactions | 159 | 160 |
| Report counters | 1762–1922, missing 1811 and 1905 | 1933–2092, continuous |
| IN-only transactions marked incomplete | 1,243 | 0 |
| OTHER packets with PID errors | 2 | 0 |
| Standalone ACKs | 2 | 0 |
| CRC error flags / reported packet drops | 0 / 0 | 0 / 0 |

Auto contains 1,245 rows with `resp_name=NONE`, including the two OTHER
rows. The 1,243 isolated IN tokens do not establish 1,243 lost reports.
The host polls more often than the device produces data.

## Two examples in the raw capture

| Missing report | JSONL seq (IN / OTHER / ACK) | Time of OTHER | Raw byte offset¹ | IN → OTHER / IN → ACK |
| --- | --- | ---: | ---: | ---: |
| 1811 | 512 / 513 / 514 | 2.475156 s | 13086 | 325 / 735 ticks |
| 1905 | 1468 / 1469 / 1470 | 7.175226 s | 37506 | 320 / 730 ticks |

¹ Zero-based offset of the first malformed PID byte in `seg-00000001.upv`.
The clock is 60 MHz. In the 159 good auto transactions, IN → DATA took
210–220 ticks (usually 215), and IN → ACK took 725–735 ticks.

```text
1811  expected DATA1   4b 55 50 56 33 13 07 02 a5 56 9e
      captured OTHER   b2 9a 99 38 10 28 b5 f2 f4
1905  expected DATA1   4b 55 50 56 33 71 07 01 a5 49 d6
      captured OTHER   b2 9a 89 3b 08 28 4d b2 f6
```

Both neighboring reports are DATA0 in each case. The expected bytes above
are reconstructed from the counter, GPIO pattern, DATA toggle and USB
CRC16. Read each byte least-significant bit first. In both examples,
`captured_bits[0:67] == expected_bits[21:88]`, including the entire CRC.
The final five captured bits are `01111`. At 12 Mb/s, 21 bits take
1.75 µs, or 105 ticks. The offset is consistent with a late receive
start. An independent electrical trace would be needed to confirm the cause.

**Workaround** — Select `--speed fs` for known full-speed traffic.

**Evidence** — The attached ZIP includes the original cache segment,
`auto.jsonl`, the appended rows as `fs-only.jsonl`, and `verify.py`.
Run `python verify.py` in the extracted directory to check the counts,
raw bytes and bit alignment without a sniffer.
