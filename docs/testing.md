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
Result on 2026-12-01 (gateway 0.2.0 + registration, virtual ESP32 starting at 0.2.0):

```
PASS  HELLO handshake  protocol v1, firmware 0.2.0, caps 0x0077, wifi not set up
PASS  Fresh device is not set up  chat refused before setup (Wi-Fi not connected)
PASS  Setup 1/3: scan Wi-Fi  HomeNet-2G, CoffeeShop, Neighbor-WiFi
PASS  Setup 1/3: wrong Wi-Fi password is rejected
PASS  Setup 1/3: join HomeNet-2G  connected
PASS  Setup 3/3: wrong PIN is refused  "Wrong setup PIN. 4 tries left this hour."
PASS  Setup 3/3: right PIN registers the calculator  registered as "E2E Test CE"
PASS  Models from the gateway  3 models, current "Groq fast"
PASS  Chat: streamed AI reply  "42" (first text 629 ms)
PASS  Chat: follow-up keeps context  "50" (remembered the earlier answer)
PASS  History: list and read the chat  4 messages
PASS  Settings: change AI model  switched to "Groq smart" and back
PASS  Dashboard shows the calculator and its usage  2 requests counted, Groq requests left 998/1000
PASS  Updates: check GitHub release via gateway  running 0.2.0, latest 0.2.1: update ready flag set
PASS  Updates: install (download from GitHub via gateway)  SHA-256 verified, rebooted into 0.2.1
PASS  Updates: push firmware over the link (Mac app path)  calcchat-calc-0.2.1.bin accepted
PASS  Factory reset  Wi-Fi, pairing and chats erased
PASS  Cleanup  test calculator removed from the gateway
18/18 passed; 2313 requests, 0 retries, 0 timeouts
```

The Mac app's protocol library has the same flow as an XCTest:

```bash
cd mac-bridge
CALCCHAT_E2E=1 CALCCHAT_PIN=<setup PIN> swift test
```

It passed: scan, join, set up as "Mac E2E", chat ("Hello world."), system info, firmware status, factory reset.

## Not covered yet

- The calculator apps' screens, against the virtual ESP32. That needs emulators: CEmu for the CE (its UART needs a small patch to reach a serial port) and TilEm for the SE (link-port bridge). Both need ROM dumps from your own calculators.
- Real hardware: UART pads, the link-port handshake, sleep and wake, and power.
