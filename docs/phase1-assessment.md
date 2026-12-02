# CalcChat — Phase 1 Technical Assessment

Status date: 2026-12-01 · Author: Arxhsz (with Claude Code)

This document records what is known, what is assumed, and what must be measured before the
TI-84 Plus CE ↔ ESP32-S3 UART link can be called working. Nothing here is a hardware test result.

---

## 1. Existing project inventory

`~/CalcChat` was empty when this assessment started. Prior work lives in `~/CE-UART`:

| Path | What it is | State |
|---|---|---|
| `project/src/main.c` → `UARTTEST.8xp` | Continuous `0x55` transmitter, scratch-register probe | Builds (binary dated 2026-11-30). Not known to have been run on hardware. |
| `loopback/src/main.c` → `UARTLOOP.8xp` | 16-byte TX→RX test; needs a physical TX–RX jumper | Builds. Not known to have been run on hardware. |
| `uploader/upload.cjs` | Node + `ticalc-usb` sender for `.8xp` files over the CE's own USB | Works with unmodified Mini-USB, consistent with the no-USB-modification rule. |
| `CEdev/` | CE C/C++ toolchain v15.0 (macOS) | Installed. |
| `node/` | Local Node.js 22 | Installed. |

No ESP32 firmware, calculator chat app, backend, Silver Edition code, or Studio code exists yet.
There are no CalcGPT references and no USB/MOSFET-switching code in these files.

### Problems found in the existing diagnostics

1. **Baud label mismatch.** Both programs use `DIVISOR 26`. UARTTEST says 115200 and UARTLOOP says 57600.
   Under the CEmu clock model (see §2), 26 gives about 115 385 baud. The UARTLOOP label is wrong.
2. **FIFO state never set.** Neither program writes FCR (`+0x08`). The FIFO state the OS leaves behind is unknown.
   Both should explicitly enable and clear the FIFOs.
3. **No internal-loopback test.** MCR bit 4 (`+0x10`) loops TX to RX inside the controller.
   That proves the UART block is alive on *this* non-Python board without trusting any pad. It should be the first test run.
4. **No pin-level diagnostics.** The programs cannot send a slow idle-high/idle-low pattern for a multimeter,
   show received bytes, echo, or sweep the divisor. All four are needed for pad identification without a logic analyzer.
5. **Read-to-clear side effects.** UARTLOOP reads LSR twice per byte; error bits clear on read.
   This is harmless today but should be fixed in the rewrite.

These problems will be fixed in a single `diagnostics/uartdiag` program rather than by patching both files.

---

## 2. CE UART: research findings

| Fact | Source | Confidence |
|---|---|---|
| A UART lives at port `0xE000–0xEFFF`, memory-mapped at `0xF90000`, readable and writable from user code | WikiTI `84PCE:Ports:E000`, `…By_Address` | Community-documented |
| It is "an FTUART010 (16550A-compatible)" and is "connected to the ARM coprocessor on Python Edition" | WikiTI E000 | Community-documented |
| Register stride is 4 bytes: RBR/THR/DLL `+00`, IER/DLM `+04`, IIR/FCR `+08`, LCR `+0C`, MCR `+10`, LSR `+14`, MSR `+18`, SCR `+1C`. Extra read-only registers sit at `+68/+6C/+70`. | WikiTI E000 and CEmu `core/uart.c` agree | Strong |
| 16-byte FIFO; MCR bit 4 is loopback | CEmu `uart.h`/`uart.c` | Emulator model |
| **Baud = 3 MHz / divisor, with no ×16 factor.** CEmu schedules the UART on `CLOCK_3M`, with character time = divisor × bits. | CEmu `uart.c` | Emulator model; must be measured on hardware |
| `0xF80000` is the **SPI** controller (port `0xD000`), used for the LCD and, on Python models, the coprocessor. It is not a UART. | WikiTI D000 | Community-documented |
| No documented control-port bit enables the UART or muxes its pins | CEmu `control.c`, WikiTI Control page | Absence of evidence only |
| ESPCalc (rev C) used **bit-banged GPIO**, not the UART: ports `0x0B`/`0x0C` bit 0, then a charge-enable GPIO after TP06A/TP09A pads were damaged. It powered the ESP32 from TP27 3.3 V. | ESPCalc-Public `esp.asm`, Cemetech t=18834 | Source code; rev C only |
| On revision M boards, TP06/TP09 are gone and TP07/TP08 (left of the ASIC) have unknown function. They idle around 2.9 V. | Cemetech t=18829 | Forum measurements |
| `srldrvce` in the toolchain is USB CDC only and never touches the hardware UART | toolchain `srldrvce.s` | Verified |

**What this means for the plan.** The divisor in the existing code is probably right. The open question is no longer
whether the controller exists. It is whether the controller's TX/RX balls reach any pad on a **non-Python** board.
On Python boards they route to the SAMD21 footprint (`U01E`). On this board they may run only to unpopulated pads,
pass through missing series resistors, or not be bonded at all. That can only be answered with a meter on the real board.

**Fallback if the UART pins are not reachable.** Use the CE's GPIO ports (`0x07–0x0C`) bit-banged, as ESPCalc did.
This works but is slower, CPU-bound, and some GPIO writes need privileged access. It stays a fallback only.

---

## 3. Confirmed decisions vs. unverified assumptions

**Confirmed (by the project spec):** internal UART on the CE; Mini-USB untouched; no USB OTG; no 2N7002/MOSFET switching;
ESP32-S3 SuperMini; TPS63070 → 3.3 V from the calculator battery; TI-Link transport for the SE; remote AI inference;
PlatformIO firmware; CE C toolchain; SPASM-ng for the SE.

**Unverified (do not build on these yet):**

- That the UART TX/RX signals reach the pads where the black and green wires are soldered.
- Which wire is TX, RX, or something else. Colour means nothing.
- Logic level. 3.3 V is expected and unmeasured; the rev M test points idle at about 2.9 V.
- The 3 MHz UART clock and divisor 26 ≈ 115 200 baud.
- Whether series resistors or pull-ups near `U01E` are unpopulated.
- Board revision. `B21401426` is not the revision letter; the letter is the last character of the date code on the back label, e.g. `L-0516C`.
- SuperMini flash size (4 MB) and PSRAM (claimed 2 MB).
- TPS63070 module output voltage, quiescent current, and enable pin.
- That `GPIO4`/`GPIO5` are suitable. They are RTC-capable and are not strapping pins, so the choice looks good; this still needs a bench check.

---

## 4. Electrical risks to resolve before connecting the ESP32

1. **Backfeed.** An ESP32 TX pin idling high into the calculator RX while the CE's 3.3 V rail is off
   can power the ASIC through its ESD diodes. Firmware must float the TX pin (input, no pull) before deep sleep.
   A 1 kΩ series resistor on each signal line is cheap insurance. The resistors are already on hand.
2. **Contention.** If a "TX" pad is actually an output of something else, two push-pull drivers will fight.
   Probe the pad first; connect only through 1 kΩ until direction is proven.
3. **SuperMini sleep current.** These boards usually carry a power LED (about 1–3 mA, permanently on)
   and an LDO on the 3V3 pin. Feeding 3.3 V into the 3V3 pin bypasses the LDO, but the LED must be removed
   or it will drain the battery all day. Measure board current in deep sleep before installation.
4. **Li-ion overdischarge.** At about 60 µA total (TPS63070 Iq plus ESP32 deep sleep plus leakage), drain on a
   roughly 1200 mAh pack is negligible. With the LED left on it is not. Battery-voltage monitoring costs a divider and its own leakage;
   decide after measuring.
5. **Wake signal.** CE TX idle level must be measured in three states: calculator off, on at the homescreen, and UART configured.
   Until then the wake design (ext0/ext1 on GPIO4) is a proposal.

---

## 5. UART verification procedure

Tools: multimeter, USB-UART adapter (3.3 V logic), ESP32 dev board. No logic analyzer needed.

**Step 0 — Identify (power off, battery disconnected).**
Photograph the soldered pads and trace them to `U01E` pins. Check continuity from each wire to `TP-GND1`
(it must not be a short), to `VCBAY+`, and to the ATSAMD21E footprint pads. On the SAMD21E, PA10/PA11 or PA22/PA23 are typical SERCOM UART pins;
compare against the footprint pinout.

**Step 1 — Controller alive (no wiring involved).**
UARTDIAG internal loopback (MCR bit 4): write bytes, read them back. A pass proves the block responds on this board.
Also dump `+68/+6C/+70` and LSR.

**Step 2 — Find TX with a meter.**
UARTDIAG "DC hold" mode drives TX high (idle), then low (BREAK via LCR bit 6) for several seconds each.
A pad that toggles between about 3.3 V and 0 V is TX. Record the voltage. That reading is the logic level.

**Step 3 — Decode TX.**
Wire the pad through 1 kΩ to the USB-UART adapter RX, with GND to `TP-GND1`. Send `U` and `HELLO\r\n` at divisor 26.
If the output is garbage, sweep the divisor (13/26/52/104) and the adapter baud to measure the real clock.

**Step 4 — Find RX.**
Candidate pad through 1 kΩ to the adapter TX. UARTDIAG displays received bytes and LSR error bits.
Typed characters must appear on the calculator screen.

**Step 5 — Bidirectional.**
UARTDIAG echo mode, then 1000-byte pattern runs in both directions, counting errors.

**Step 6 — Swap in the ESP32.**
Bridge firmware: UART1 (GPIO4 RX, GPIO5 TX) ↔ USB-CDC log, with byte and error counters.

**Step 7 — Regression.**
Confirm normal calculator behaviour: charging, USB link, sleep/APD, reset, and running TI-OS apps with the wires attached.

---

## 6. Priorities

1. `diagnostics/uartdiag` — one CE program with menu-driven internal loopback, DC hold, TX patterns, RX monitor, echo, divisor sweep, and register dump. Every wait has a timeout; registers are restored on exit.
2. Pad identification and Steps 0–5 above (needs your hands, a meter, and photos).
3. `firmware/` PlatformIO skeleton, plus a bridge sketch and a board check (flash size, PSRAM, chip revision).
4. TPS63070 module and SuperMini current measurements.
5. Protocol v1 (framed, CRC-16, versioned) on both sides, still over the diagnostic link.
6. Sleep/wake, then the CE chat app, then Wi-Fi provisioning and the AI gateway (Cloudflare Worker; provider selection is not yet researched).
7. Silver Edition / TI-Link, then Studio.

## Sources

- WikiTI E000 (UART): https://wikiti.brandonw.net/index.php?title=84PCE:Ports:E000
- WikiTI D000 (SPI): https://wikiti.brandonw.net/index.php?title=84PCE:Ports:D000
- WikiTI port map: https://wikiti.brandonw.net/index.php?title=Category:84PCE:Ports:By_Address
- CEmu UART model: https://github.com/CE-Programming/CEmu/blob/master/core/uart.c
- ESPCalc-Public: https://github.com/dnmalenke/ESPCalc-Public
- Cemetech ESPCalc: https://www.cemetech.net/forum/viewtopic.php?t=18834
- Cemetech CE PCB I/O: https://www.cemetech.net/forum/viewtopic.php?t=18829
