# CalcChat Bridge for Mac

A native macOS app (SwiftUI, macOS 14+) that talks protocol v1 to the CalcChat ESP32:

- **Through the calculator:** on the TI-84 Plus CE open *Settings › USB bridge*, then plug the calculator's USB port into the Mac.
  The CE appears as a USB serial port and relays bytes to the ESP32 on its internal UART.
- **Directly:** plug the ESP32-S3's own USB-C port into the Mac. The `calc` firmware answers frames on USB as well as on the UART.

| Section | What it does |
|---|---|
| Overview | ESP32 system info (firmware, slot, memory, Wi-Fi, pairing) |
| Wi-Fi | Status, saved networks, scan and join, forget |
| Pairing | Get a pairing code to approve on the gateway dashboard |
| Chat | Chat list, transcripts, and live streaming replies through the ESP32 |
| Firmware | Check/install from the gateway, or upload a `firmware.bin` over the link (SHA-256 verified, rollback-protected) |
| Settings | AI model, streaming, sleep time, factory reset |
| Console | Protocol events and any ESP32 console text |

## Build

```bash
cd ~/CalcChat/mac-bridge
swift test                      # protocol codec tests (frames match shared/frame.c)
bash scripts/make-app.sh        # -> build/CalcChat Bridge.app (ad-hoc signed)
open "build/CalcChat Bridge.app"
```

## Status

| Part | State |
|---|---|
| Builds with Swift 6.4 / Xcode 26.6, no warnings | ✅ |
| Protocol codec | ✅ 5 tests; frame bytes identical to the C and Python implementations |
| App launches | ✅ (window not yet visually reviewed) |
| Against a real ESP32 or CE bridge | ❌ not yet run (no hardware) |
