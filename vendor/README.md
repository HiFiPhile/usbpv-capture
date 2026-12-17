# Vendor firmware and archived SDK binaries

`v3/capture.bin` contains the volatile capture FPGA bitstream sent by
`usbpv3-cli` 0.1.4. Both builds check its SHA-256 and embed the bytes.
See [native protocol](../docs/reference/native-protocol.md#fpga-image-provenance)
for provenance and compatibility. Check vendor redistribution terms before
publishing this image.

The remaining binaries are original SDK references for the historical
examples. Native WinUSB/libusb capture does not use them.

- `windows-x64/` contains the runtime-isolated 64-bit Windows DLL bundle.
- `windows-x86/` contains the original 32-bit Windows DLL bundle.
- `linux-x64/` contains the original 64-bit Linux shared library.
- `original/windows-x64/` preserves the unmodified Windows x64 inputs used to
  recreate the isolated bundle.
- `original/sample-binaries/` preserves the vendor's prebuilt SDK examples.

See the archived [Windows runtime isolation guide](../docs/guides/windows-runtime-isolation.md)
for the provenance and preparation of the Windows x64 DLLs.
