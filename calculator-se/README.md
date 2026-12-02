# CalcChat for the TI-84 Plus SE / Silver Edition

The monochrome version of CALCHAT: a one-page **Flash application** (`CALCHAT.8xk`), signed with TI's public freeware key `0104`.
It has the same menus as the CE app: splash, New Chat, Chat History, Networks, Settings (pair, ESP32 update, model, streaming, reconnect, factory reset), System Info.
They are drawn on the 96×64 screen with a 3×5 font, which gives 24 columns × 10 rows.
The ESP32 connects through the calculator's **2.5 mm link port**, so the case stays closed.

## Status

| Part | State |
|---|---|
| Builds (SDCC 4.6, one 16 KB page, 98% full) | ✅ |
| Signature | ✅ `rabbitsign -c` validates it |
| Protocol framing | ✅ the same `shared/frame.c` / `payload.c` as the CE app and ESP32 |
| On a real TI-84 Plus SE | ❌ **not yet run**. No SE emulator or ROM is set up here. |
| Link-port handshake with the ESP32 (`env:se` firmware) | ❌ not yet run. Both sides are written to the same rules (`src/tilink.h`). |

## Wiring (test setup)

A 2.5 mm stereo plug into the calculator's link port:

| Plug | ESP32-S3 SuperMini | Notes |
|---|---|---|
| Tip | GPIO4 | open-drain; also the wake input |
| Ring | GPIO5 | open-drain |
| Sleeve | GND | |

**Measure first.** With the calculator on and nothing plugged in, measure tip-to-sleeve and ring-to-sleeve.
The ESP32 pins are not 5 V tolerant, so connect them only if both read 3.6 V or less.
A 330 Ω resistor in series with each line is cheap protection.
Neither side ever drives a line high: each only pulls low or lets go, so nothing fights.

Flash the ESP32 with the SE firmware: `cd firmware && ~/.platformio/penv/bin/pio run -e se -t upload`.

## Build

```bash
cd calculator-se
make            # -> bin/CALCHAT.8xk
```

You need SDCC (`brew install sdcc`) and rabbitsign, an open-source signing tool (GPL-3).
It is used only as a build tool; get it from github.com/abbrev/rabbitsign and build it with `./configure && make`. The makefile expects it at `~/.local/bin/rabbitsign`.

## Install

Send `CALCHAT.8xk` with TI Connect CE or TiLP. Then run it from `[apps]`.

## Notes

- RAM used while running: plotSScreen (screen), saveSScreen (link frame), appBackUpScreen (chat text), tempSwapArea (globals), textShadow (typed text; cleared on exit).
- Prompts are capped at 120 characters on the SE. Chats are stored on the ESP32 and shared with the History screen.
- The CPU runs at 6 MHz because the link timing loops assume it.
