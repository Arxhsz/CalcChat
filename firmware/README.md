# CalcChat ESP32-S3 Firmware

Firmware for the ESP32-S3 SuperMini inside the calculator:

```
TI-84 Plus CE --UART (GPIO4/5), protocol v1--> ESP32-S3 --HTTPS, device token--> Gateway --> Groq
```

The ESP32 answers the calculator's requests (protocol: [docs/protocol.md](../docs/protocol.md)).
It manages Wi-Fi, stores chats on flash, streams AI replies from the gateway ([docs/gateway-api.md](../docs/gateway-api.md)), and deep-sleeps when the app is closed.

## Status

| Part | State |
|---|---|
| Builds (pioarduino 55.03.312 / Arduino-ESP32 3.3.12) | ✅ `calc` and `bench`; 0 warnings in project code |
| Size | ✅ 1.15 MB app / 1.5 MB slot, so A/B OTA slots fit in 4 MB; 54 KB static RAM |
| HTTP/chunked/NDJSON parsers | ✅ 35 host checks (`make -C test/host test`, ASan/UBSan) |
| Root CAs | ✅ verified: the embedded bundle alone validates the live gateway (TLS 1.3) |
| Protocol codec | ✅ calcsim frames are byte-identical to `shared/frame.c` |
| **Running on a real board** | ❌ **not yet flashed.** Everything below the line "builds" is untested on hardware |
| Calculator UART link, sleep/wake | ❌ blocked on CE pad identification (docs/phase1-assessment.md) |
| OTA updates | ❌ not implemented (partitions reserved) |

## Flash and first-time setup

You need the SuperMini plugged into the Mac by its own USB-C port. The calculator is not needed.

```bash
cd ~/CalcChat/firmware
~/.platformio/penv/bin/pio run -e calc -t upload
~/.platformio/penv/bin/pio device monitor -e calc
```

PlatformIO's own Python is used because the Homebrew `pio` runs on Python 3.15, which this platform rejects.
If the upload can't find the board, hold **BOOT**, tap **RESET**, release BOOT, and retry.

In the monitor, type:

```
wifi add "Your 2.4GHz WiFi" yourpassword
gw url https://calcchat-gateway.<your-subdomain>.workers.dev
gw token <paste the token from backend/.device-token>
gw models
ai what is the derivative of x^3
status
```

`ai` streams a reply straight from the gateway. That proves Wi-Fi, TLS, the token and streaming work, all without a calculator.
Settings live in NVS and survive re-flashing. `factory` (typed twice) erases everything.

Alternatively, `setup` starts the phone hotspot (`CALC-XXXX`). Join it and open http://192.168.4.1 to pick a network and paste the gateway URL and token.

## Bench test of the calculator protocol (no calculator)

Two ways to exercise the full protocol path with `tools/calcsim.py`. It behaves like the CE app: master role, 3×400 ms retries, a 150 ms STREAM poll.

```bash
python3 -m pip install pyserial
python3 tools/calcsim.py --selftest
```

**A. Over the board's USB.** No wiring needed. Settings from the `calc` setup above are kept.

```bash
~/.platformio/penv/bin/pio run -e bench -t upload
python3 tools/calcsim.py /dev/cu.usbmodem*        # then type a message, /chats, /info, /scan ...
```

**B. Over the real UART pins** (`calc` build), using your USB-UART adapter **at 3.3 V logic**:

| Adapter | SuperMini |
|---|---|
| TX | GPIO4 (calc RX side) |
| RX | GPIO5 (calc TX side) |
| GND | GND |

```bash
python3 tools/calcsim.py /dev/cu.usbserial-XXXX
```

Path B tests exactly the pins and baud rate the calculator will use. Do it before soldering anything to the CE.
Note: in the `calc` build the ESP32 deep-sleeps after `sleep_min` minutes without requests (default 5). Type `nosleep` in the USB console while testing.

## Calculator wiring (preliminary)

| CE (unverified pads) | ESP32-S3 | Notes |
|---|---|---|
| UART TX | GPIO4 (RX, wake input) | via 1 kΩ |
| UART RX | GPIO5 (TX) | via 1 kΩ; the firmware floats it before sleep (no back-feed) |
| GND | GND | |
| Battery → TPS63070 3.3 V | 3V3 | Remove the SuperMini's power LED before installing. |

## Design

- **Protocol server** (`src/protocol/`): answers every v1 request. It replays its cached reply when the calculator retries with the same sequence number (`SEQ`), so `PROMPT` is never run twice.
- **Gateway task** (`src/ai/`, core 0): HTTPS POST with the device token, chunked + NDJSON stream into a 4 KB reply buffer. `STREAM` reads from that buffer, so the UART link never waits on the network.
- **Wi-Fi** (`src/net/wifi_manager.*`): up to 10 profiles in priority order, non-blocking reconnects, async scan. The Arduino core's own credential storage is disabled.
- **Setup hotspot** (`src/net/provisioning.*`): WPA2 with a random 12-character password and a static page. Network names are inserted as text, never HTML, and the token is never sent back to the browser. The hotspot turns itself off after 10 min, or 20 s after connecting.
- **Chats** (`src/storage/chat_store.*`): `/c/<id>.m` + `/c/<id>.t`, 20 chats max with the oldest evicted. Transcripts compact from 16 KB to 12 KB by an atomic rename. The newest ~12,000 chars are sent as context.
- **Sleep** (`src/power/`): sleeps on `SLEEP`, after idling, or on a wake with no HELLO within 5 s. Before sleeping it reads the RX level and arms ext0 on the opposite level, so a line held low by a powered-off CE can't cause wake loops. **Provisional.**
- **TLS roots** (`src/net/ca_roots.h`): Let's Encrypt, Google Trust Services, SSL.com and Sectigo roots from Mozilla's store. Regenerate with `tools/gen_ca_roots.py` (curl.se/ca/cacert.pem).

## Known limitations

- The baud rate (115200) and wake behaviour depend on unmeasured CE hardware.
- PSRAM is not enabled because it's unverified on these boards. `status` reports what the chip says.
- The rate limit and quota live in the gateway. The ESP32 only shows the error text.
- The gateway URL and token can be set from the console or the setup page, but not yet from the calculator.
- No OTA yet. Recovery and updates are over the SuperMini's USB-C, so keep it reachable when installing.
