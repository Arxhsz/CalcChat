# CalcChat for TI-84 Plus CE

Native CalcChat app (`CALCHAT.8xp`, version 0.2.0). It speaks [protocol v1](../docs/protocol.md) to an ESP32 over the CE's internal UART.
A built-in **demo responder** stands in for the ESP32, so the whole app can be used before any hardware is wired.

## Status

| Part | State |
|---|---|
| Builds with CEdev v15.0 | ✅ verified. No warnings; 35.5 KB. |
| Framing, CRC, retries, demo responder (incl. pairing/update/reset) | ✅ 158 host checks pass under ASan/UBSan (`make -C tests test`) |
| USB bridge (srldrvce CDC device mode) | ❌ not yet run on a calculator |
| UI on a real calculator or CEmu | ❌ **not yet run.** CEmu is not installed and needs a ROM dumped from your calculator. |
| UART link to an ESP32 | ❌ not verified. Pads, baud and clock are unconfirmed (`docs/phase1-assessment.md`). ESP32 firmware builds (`../firmware`) but has not run on a board. |

## Build

```bash
export PATH="$HOME/CE-UART/CEdev/bin:$PATH"
make            # -> bin/CALCHAT.8xp
make -C tests test   # host tests (macOS/Linux cc)
```

## Install

1. Send the [CE C libraries](https://github.com/CE-Programming/libraries/releases) (`clibs.8xg`) to the calculator once. They provide graphx and fileioc.
2. Send `bin/CALCHAT.8xp`, e.g. `node ~/CE-UART/uploader/upload.cjs bin/CALCHAT.8xp`. This uses the stock Mini-USB port.
3. Run it from `[prgm]`, or with an apps launcher such as Cesium.

Without the ESP32, the startup screen reports "ESP32 not responding". Press **[window] Demo** to switch to demo mode.

## Keys

The five keys under the screen are soft keys. Their labels are drawn on the bottom bar.

| Where | Keys |
|---|---|
| Everywhere | `[y=]` back, `[clear]` back or clear, arrows to move, `[enter]` select |
| Text entry | Green ALPHA legends type letters. `[alpha]` (or `[zoom]`) cycles **abc → ABC → 123**. `[0]` or `[X,T,θ,n]` types a space. `[del]` erases. |
| Chat | `[enter]`/`[graph]` send, `[up]`/`[down]` scroll, `[trace]` stop reply, `[window]` new chat |
| History | `[window]` rename, `[zoom]`/`[del]` delete, `[trace]` reload |
| Networks | `[window]` scan and join, `[trace]`/`[del]` forget |
| Settings | Pair calculator, ESP32 firmware update, USB bridge (Mac app), Factory reset, UART tests |

In letter modes, these keys type punctuation: `[3]` `'`, `[+]` `"`, `[.]` `:`, `[(-)]` `?`, `[vars]` `.`, `[stat]` `,`.
123 mode has digits, operators, and `= < > ! ? % # & @ _ ;` on the top-row keys.

## Layout

```
src/
  main.c          entry: config, startup, menu, SLEEP on exit
  app.c           settings appvar (CCHATCFG), heartbeat, reconnect
  link.c          request/response engine: seq, 3x400 ms retries, timeouts
  frame.c         framing + CRC-16 (shared/calcchat_protocol.h)
  payload.c       bounds-checked encode/decode
  transport.h     byte transport interface
  uart.c          0xF90000 16550-style UART driver, internal + pad loopback tests, TX meter toggle
  demo.c          simulated ESP32 (also the firmware's reference behaviour)
  ui.c input.c wrap.c        theme, drawing, dialogs, text entry, word wrap
  scr_*.c         startup/menu, chat, history, networks, settings, info
tests/host_test.c host tests for the portable modules
```

## Design notes

- **Calculator is master.** It reads the UART only while waiting for a reply, in a tight loop. This keeps the 16-byte FIFO from overflowing while the screen redraws. Streaming is pulled 128 bytes at a time every 150 ms.
- **Retries are safe.** The ESP32 must cache its last reply per `SEQ`. The demo responder does, and a test proves a retried PROMPT is not stored twice.
- **Network text is sanitised.** Control bytes cannot forge transcript role markers. Non-ASCII renders as `?`.
- **The calculator holds only a 6 KB transcript tail.** Full history lives on the ESP32.
- **No exam-mode bypass or hiding features**, per the project scope.

## Known limitations

- Untested on device. Expect layout and keypad adjustments after the first run.
- No key auto-repeat. Arrows scroll 3 lines per press.
- The UART wake (50 ms BREAK) and divisor 26 ≈ 115200 baud are provisional.
- The CE's FIFO-control state from before the app ran cannot be read back. The app leaves FIFOs enabled on exit.
- Settings are archived on exit. A full archive can trigger the OS garbage-collect prompt.
