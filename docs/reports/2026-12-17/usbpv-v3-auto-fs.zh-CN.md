# USBPV v3 自动速率模式下，全速 HID 的 DATA1 包偶发 PID 误码

**2026-12-17 · Windows 10 专业版 22H2（19045.7807）· usbpv3-cli 0.1.4**

在已完成枚举的 12 Mb/s 全速总线上，使用原厂 CLI 的 `--speed auto` 抓包时，
两个预期的 DATA1 包被识别为 9 字节的 `OTHER` 包，均标记为 `pid_err=true`。
每个异常包后都有一个单独的 ACK。两次异常的位偏移完全相同，均能从预期
DATA1 包的第 21 位（从 0 开始计数）匹配到 CRC 末尾。保持接线不变，
改用 `--speed fs` 后，报告序号连续。

**烦请检查自动模式下的全速接收对齐及事务分组逻辑。**
两次异常包的起始时间戳都比通常值晚了 105～110 个时钟周期，而 ACK 的时间正常。

## 复现步骤

- 抓包器为 USBPV CH56x `R9GF6P0`，硬件版本 `1701`，MCU 固件
  `2026.12.09.212`，逻辑版本 `0x03`，采集模块 `4302`。监控端使用 SuperSpeed 连接。
- 被测设备为 NanoCH32V305，使用 USBHS 口，通过 TinyUSB 的 `TUSB_SPEED_FULL`
  强制工作在**全速**。使用通用 HID 中断 IN 端点 `0x81`，本次设备地址为 5，
  每个报告 8 字节，轮询间隔 2 ms。
- 测试固件每 50 ms 翻转一个 GPIO 并发送一个报告，格式为
  `55 50 56 33 <计数低字节> <计数高字节> <引脚状态> A5`。
  计数值为 `n` 时，引脚状态为 `(n & 3) ^ ((n >> 1) & 1)`。PC0 接 IO1，PC1 接 IO0。
- 两次抓包之间保持设备持续运行，只切换抓包器速率。硬件过滤器排除 SOF 和 NAK，
  保留 NONE 及错误记录。数据均由原厂 CLI 直接导出。

确认抓包器空闲，在 PowerShell 中执行以下命令。请替换为实际序列号并选择空闲端口。
使用新的缓存目录，确保未通过 `USBPV_CACHE_DIR` 指定其他缓存路径。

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

第二次导出包含第一次的全部记录。统计固定全速结果时，只取第二次新增的记录。
PID 错误为偶发现象，必要时可重复上述对照测试。

## 预期与实测

两种模式下，HID 报告序号都应连续。每次成功传输应将 IN、DATA0/1 和 ACK
归入同一事务。对 NAK 轮询的过滤结果也应一致。

| 原厂 CLI 导出结果，每次约 8 秒 | 自动速率 | 固定全速 |
| --- | ---: | ---: |
| 合并导出文件中的 seq 范围 | 1～1647 | 1648～2047 |
| IO 事件数 | 161 | 160 |
| 完整的 IN + DATA + ACK 事务 | 159 | 160 |
| HID 报告计数值 | 1762～1922，缺少 1811 和 1905 | 1933～2092，连续 |
| 仅含 IN 且标记为 incomplete 的事务 | 1,243 | 0 |
| 标记 PID 错误的 OTHER 包 | 2 | 0 |
| 单独出现的 ACK | 2 | 0 |
| CRC 错误标志数 / 抓包器报告的丢包数 | 0 / 0 | 0 / 0 |

自动模式共导出 1,245 条 `resp_name=NONE` 的记录，其中含两条 OTHER 记录。
主机轮询频率高于设备生成报告的频率，因此不能据此认定丢失了 1,243 个 HID 报告。

## 两次异常的原始数据

| 缺失的报告 | JSONL seq（IN / OTHER / ACK） | OTHER 时间 | 原始字节偏移¹ | IN → OTHER / IN → ACK |
| --- | --- | ---: | ---: | ---: |
| 1811 | 512 / 513 / 514 | 2.475156 s | 13086 | 325 / 735 周期 |
| 1905 | 1468 / 1469 / 1470 | 7.175226 s | 37506 | 320 / 730 周期 |

¹ 从 `seg-00000001.upv` 文件头开始计数，偏移 0 为首字节，表中位置指向异常 PID 字节。
硬件时钟为 60 MHz。自动模式下的 159 次正常事务中，IN → DATA 间隔为
210～220 周期（通常为 215），IN → ACK 间隔为 725～735 周期。

```text
1811  预期 DATA1   4b 55 50 56 33 13 07 02 a5 56 9e
      实测 OTHER   b2 9a 99 38 10 28 b5 f2 f4
1905  预期 DATA1   4b 55 50 56 33 71 07 01 a5 49 d6
      实测 OTHER   b2 9a 89 3b 08 28 4d b2 f6
```

两次异常前后的相邻报告均为 DATA0。根据报告计数值、GPIO 状态、DATA 翻转规则
及 USB CRC16 可重建上述预期数据。将每个字节按低位在前展开，两次均满足
`captured_bits[0:67] == expected_bits[21:88]`，包含完整 CRC。
实测末尾额外的 5 位均为 `01111`。在 12 Mb/s 下，21 位对应 1.75 µs，
即 105 个时钟周期。现象与接收起点偏晚相符，具体原因仍需通过独立的电气测量确认。

**临时解决办法**　已知目标工作在全速时，使用 `--speed fs`。

**附件**　ZIP 内含原厂缓存文件、`auto.jsonl`、仅保留第二次新增记录的
`fs-only.jsonl` 和 `verify.py`。解压后执行 `python verify.py`，
无需连接抓包器即可核对记录数、原始字节和位偏移。
