# CalcChat

AI chat on a TI-84 Plus graphing calculator. An ESP32-S3 inside the calculator provides Wi-Fi.
A small Cloudflare Worker you deploy talks to free AI models. The calculator app does the rest.
By **Arxhsz**. MIT License.

Website and pairing page: **https://arxhsz.github.io/CalcChat/**

```
TI-84 Plus CE --UART--> ESP32-S3 --HTTPS--> your gateway (Cloudflare Worker) --> Groq / Gemini / Workers AI
TI-84 Plus SE --link port (2.5 mm)--^          ^-- latest GitHub Release (ESP32 firmware updates)
Mac (CalcChat Bridge) --USB--> CE --UART--^
```

| Folder | What |
|---|---|
| `calculator-ce/` | CALCHAT for the TI-84 Plus CE (C, CE toolchain) |
| `calculator-se/` | CALCHAT for the TI-84 Plus Silver Edition (monochrome, Flash app) |
| `firmware/` | ESP32-S3 firmware (PlatformIO / Arduino-ESP32) |
| `backend/` | Gateway: Cloudflare Worker, D1, dashboard |
| `mac-bridge/` | CalcChat Bridge for Mac (SwiftUI) |
| `site/` | GitHub Pages site |
| `shared/` | Protocol header, framing and payload codec shared by all C code |
| `docs/` | Protocol, gateway API, hardware notes |

## Setting up a calculator

Everything happens on the calculator:

1. Open *CalcChat*. The first time, a welcome screen starts the setup.
2. Pick your 2.4 GHz Wi-Fi and type its password.
3. Give the calculator a name. The ESP32 registers itself with your gateway, and you're done.

This works because ESP32 firmware you build and flash yourself carries your gateway's enrollment key (`backend/.enroll-key`, created by `backend/scripts/setup.sh`).
An ESP32 without it (for example one flashed only from a public release) asks for the 8-digit setup PIN from the dashboard instead.

Each calculator gets its own token and usage count. Its chats stay on its own ESP32.

## Updates

`scripts/release.sh X.Y.Z` builds everything and publishes a GitHub Release: ESP32 images with `manifest.json`, the calculator apps, and the Mac app.
Each gateway serves the latest release to its paired devices. The ESP32 checks every 10 minutes and downloads in the background.
The calculator's menu then shows *ESP32 update ready*; nothing installs until you choose.
Every image is SHA-256 verified and rolls back automatically if it fails to start.

## Status

Built and unit-tested. Not yet run end to end on real calculator hardware; see each folder's README for exactly what is verified.
This project has no exam-mode bypass or hiding features.
