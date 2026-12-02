# Testing without hardware

## Virtual ESP32

`firmware/tools/vesp32.py` runs the ESP32's protocol server on a Mac, on a virtual serial port at `/tmp/calcchat-vesp32`.
It talks to the real gateway for setup, chat, models and firmware updates. Wi-Fi is simulated: `HomeNet-2G` takes the password `calcchat`, and `CoffeeShop` is open.

```bash
python3 firmware/tools/vesp32.py --reset            # fresh, not set up
python3 firmware/tools/vesp32.py --reset --fw 0.2.0 # pretend to be old: tests updates
```

Anything that talks to a real ESP32 can use it: `calcsim.py /tmp/calcchat-vesp32`, the Mac app (it lists the port), and the end-to-end test.

## End-to-end test

```bash
python3 firmware/tools/e2e_test.py /tmp/calcchat-vesp32
```

It plays the calculator's part and checks every feature against the live gateway, then removes its test calculator.
Result on 2026-12-02 (local gateway with `ENROLL_KEY`, virtual ESP32 starting at 0.2.0):

```
PASS  HELLO handshake  protocol v1, firmware 0.2.0, caps 0x0077, wifi not set up
PASS  Fresh device is not set up  chat refused before setup (Wi-Fi not connected)
PASS  Setup 1/2: scan Wi-Fi  HomeNet-2G, CoffeeShop, Neighbor-WiFi
PASS  Setup 1/2: wrong Wi-Fi password is rejected  rejected
PASS  Setup 1/2: join HomeNet-2G  connected
PASS  Setup fallback: a wrong setup PIN is refused  "Wrong setup PIN. 4 tries left this hour."
PASS  Setup 2/2: ESP32 has the server key  setup needs only a name
PASS  Setup 2/2: the name alone registers the calculator  registered as "E2E Test CE" with no PIN typed
PASS  Models from the gateway  2 models, current "Groq fast"
PASS  Chat: streamed AI reply  "42" (first text 470 ms)
PASS  Chat: follow-up keeps context  "50" (remembered the earlier answer)
PASS  History: list and read the chat  4 messages
PASS  Settings: change AI model  switched and back
PASS  Dashboard shows the calculator and its usage  2 requests counted, Groq requests left 998/1000
PASS  Updates: check GitHub release via gateway  running 0.2.0, latest 0.2.1: update ready flag set
PASS  Updates: install (download from GitHub via gateway)  SHA-256 verified, rebooted into 0.2.1
PASS  Updates: push firmware over the link (Mac app path)  calcchat-calc-0.2.1.bin accepted
PASS  Factory reset  Wi-Fi, pairing and chats erased
PASS  Cleanup  test calculator removed from the gateway

19/19 passed; link stats {'requests': 2313, 'retries': 0, 'timeouts': 0}
```

Since then it also checks unique names, kick → Rejoin → rejoin, block → refused → unblock → rejoin, and Skip
this version: 23/23 against a local gateway (2026-12-02).

```
```

Run it against a local gateway with `CALCCHAT_GW=http://127.0.0.1:8790` (start it with `npm --prefix backend run dev`).

## Emulator (TI-84 Plus CE)

`tools/emu/ce_emu.py --rom <TI-84 Plus CE ROM> [--gateway URL]` runs the real CALCHAT in CEmu (headless, with
the UART patch) wired to the virtual ESP32, and screenshots every step to `tools/emu/shots/`: welcome, Wi-Fi,
name, done, a chat, the ESP32 finding the GitHub release on its own, installing it from the menu, history, info.

`tools/emu/live.py` serves the same setup as a page you can use (http://localhost:8791): the live screen, a
clickable keypad (your keyboard works too) and a stats panel with the virtual ESP32's log and the gateway
numbers. It starts factory-new, so setup begins at the welcome screen.

The Mac app's protocol library has the same flow as an XCTest:

```bash
cd mac-bridge
CALCCHAT_E2E=1 CALCCHAT_PIN=<setup PIN> swift test   # protocol-level test of the fallback path
```

It passed: scan, join, set up as "Mac E2E", chat ("Hello world."), system info, firmware status, factory reset.

## Emulator (TI-84 Plus Silver Edition)

`tools/emu/build_se.sh` builds `se-headless` from TilEm's emulator core (cloned to `~/CE-UART/tilem`; GPL, not
copied here). Its link port is wired to the virtual ESP32 through TilEm's GrayLink emulation, which speaks the
same TI link bit protocol as the SE app and the ESP32's TiLinkStream.

`tools/emu/se_emu.py --rom <TI-84 Plus SE ROM> [--gateway URL]` puts the signed `CALCHAT.8xk` into a copy of the
ROM (`se_rom_app.py`), then runs: APPS › CALCHAT, welcome, Wi-Fi, name, chat ("7×6 = 42"), the update box,
installing the GitHub release, system info. Screenshots: `tools/emu/shots/se-*.png`.

Found with it: a reply sent the instant the SE released its last acknowledgement made the SE give up, so the
ESP32 now leaves 200 µs before each byte; and the SE's 50 ms wake pulse must be dropped as a lone bit (the
firmware's 30 ms bit timeout does that; the emulator cable now does too).

## Not covered yet

- Real hardware: UART pads, the link-port handshake, sleep and wake, and power.
