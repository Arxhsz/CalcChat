# CalcChat Link Protocol v1

Status: **draft, implemented by the CE app and its built-in demo responder only.**
ESP32 firmware does not exist yet. Constants live in [`shared/calcchat_protocol.h`](../shared/calcchat_protocol.h).

The protocol is transport-independent. The same frames run over the CE's internal UART now and over TI-Link on the Silver Edition later.

## Design

- **The calculator is the master.** It sends exactly one request frame and waits for exactly one response frame.
  The ESP32 never transmits unprompted.
  - The CE UART has a 16-byte FIFO and no usable interrupt path from a C program.
  - The calculator therefore only reads while it waits for a reply, and does so in a tight loop.
  - Nothing it receives is dropped while it is busy drawing.
- **Streaming is pull-based.** The calculator polls `STREAM(offset)` about every 150 ms. Each reply carries up to 128 bytes from `offset`.
  - Lost or corrupted replies are recovered by asking for the same offset again.
  - No sliding window is needed.
- **Retransmission.** On a timeout or bad CRC the calculator resends the *same* frame with the *same* `SEQ`, up to 3 attempts of 400 ms each.
  - The ESP32 caches its last response.
  - If a request arrives with the same `SEQ` and `TYPE` as the previous one, it resends the cached response without re-executing the request.
  - This makes non-idempotent requests (`PROMPT`, `CHAT_DELETE`) safe to retry.
  - `HELLO` always executes and clears the cache.

## Frame format

```
+------+-----+------+-----+--------+--------+-----------+--------+--------+
| 0xA5 | VER | TYPE | SEQ | LEN_LO | LEN_HI | PAYLOAD.. | CRC_LO | CRC_HI |
+------+-----+------+-----+--------+--------+-----------+--------+--------+
```

- `VER` = 1. A receiver answers any other version with `ERROR(CC_ERR_VERSION)`.
- `LEN` ≤ 600. Larger values mean a bad frame: the receiver discards it and resynchronises.
- The CRC is CRC-16/CCITT-FALSE over `VER … end of PAYLOAD`. It is little-endian on the wire.
- All multi-byte integers are little-endian.
- `str` means NUL-terminated ASCII. `lstr` means a u8 length followed by bytes. `text` means the rest of the payload, unterminated.
- The receiver hunts for `0xA5`. On a CRC failure it restarts the hunt at the byte after the false `0xA5`.

The response type is `TYPE | 0x80` with the same `SEQ`. Any request may instead receive `ERROR (0xFF)`: `u8 code, text message`.

## Messages

| Req | Name | Request payload | Response payload |
|---|---|---|---|
| 0x01 | HELLO | u8 proto, u8 model (1=CE, 2=SE, 3=host app), str app_ver | u8 proto, u8 fw_major, u8 fw_minor, u8 fw_patch, u16 caps, u8 wifi_state |
| 0x02 | PING | — | u8 wifi_state, u8 busy |
| 0x03 | SLEEP | — | — (ESP32 saves state, then deep-sleeps after replying) |
| 0x04 | SYSINFO | — | text of `key\tvalue\n` lines; the calculator displays them as-is |
| 0x05 | FACTORY_RESET | text `ERASE` | — (after replying, erases settings, Wi-Fi, pairing and chats, then reboots) |
| 0x10 | NET_STATUS | — | u8 wifi_state, i8 rssi, str ssid, str ip |
| 0x11 | NET_SCAN | u8 start(1)/poll(0) | u8 scan_state, u8 count, count × { i8 rssi, u8 secure, lstr ssid } |
| 0x12 | NET_SAVED | — | u8 count, count × { u8 index, u8 priority, lstr ssid } |
| 0x13 | NET_FORGET | u8 index | — |
| 0x14 | *(retired)* | was NET_PROVISION (phone hotspot); answers UNKNOWN_TYPE | |
| 0x15 | NET_CONNECT | lstr ssid, lstr password | — (connection runs in the background; poll NET_STATUS) |
| 0x16 | PAIR | u8 action: 0 status, 1 start, 2 cancel, 3 forget token, 4 register (+ lstr name, lstr PIN; empty PIN = use the ESP32's enrollment key) | u8 pair_state, str code, str device_name, str message, u8 flags (0x01 has the enrollment key: setup needs only a name; 0x02 removed by the server owner: show Rejoin; 0x04 blocked; 0x08 the last register failed because the name is taken) |
| 0x20 | CHAT_LIST | u8 page | u8 total, u8 page, u8 count, count × { u16 id, lstr title } |
| 0x21 | CHAT_READ | u16 id, u16 offset | u16 total, u16 offset, data… |
| 0x22 | CHAT_RENAME | u16 id, lstr title | — |
| 0x23 | CHAT_DELETE | u16 id | — |
| 0x30 | PROMPT | u16 chat_id (0 = new), text | u16 chat_id |
| 0x31 | STREAM | u16 offset | u8 flags, u16 offset, data… |
| 0x32 | CANCEL | — | — |
| 0x40 | SETTING_GET | u8 key | u8 key, text value |
| 0x41 | SETTING_SET | u8 key, text value | u8 key, text value (as stored) |
| 0x50 | FW_STATUS | u8 action: 0 status, 1 check gateway, 2 install, 3 skip this version (automatic checks stop offering it; a manual check still does) | u8 fw_state, u8 percent, str current, str available, str message |
| 0x52 | FW_BEGIN | u32 size, 32 B SHA-256 | — (starts a link upload into the inactive OTA slot) |
| 0x53 | FW_DATA | u32 offset, ≤ 512 data bytes | u32 bytes written (a repeated block is accepted and ignored) |
| 0x54 | FW_END | — | — (verifies SHA-256, activates, reboots after replying) |
| 0x55 | FW_ABORT | — | — |

Pair states: 0 not paired, 1 requesting a code, 2 waiting for approval (code valid 10 min), 3 paired, 4 failed (message says why).
Firmware states: 0 idle, 1 checking, 2 up to date, 3 update available, 4 downloading/receiving, 5 verified and restarting, 6 failed.

A new firmware image must run for 60 s, or reach a planned sleep or reboot, before it is confirmed. If it crashes first, the bootloader rolls back to the previous image.

New error codes: 11 NOT_PAIRED, 12 UPDATE.
Capability bits: 0x0010 OTA, 0x0020 PAIRING, 0x0040 FACTORY_RESET (0x0008 PROVISION is retired).

### Transports

- **TI-84 Plus CE:** internal UART, 115200 8N1 (provisional).
- **ESP32 USB:** the `calc` firmware also answers frames on its USB port, shared with the text console (bytes outside frames go to the console). A host that sends HELLO with model 3 silences log text on that port.
- **CE USB bridge:** the CE app's *Settings › USB bridge* relays bytes between the CE's USB port (CDC serial) and the UART, so a computer can be the master.
- **TI-84 Plus SE:** link port (2.5 mm jack). Not implemented yet; see the SE status in the top-level README.

Wi-Fi states:

| Value | State |
|---|---|
| 0 | off |
| 1 | no saved profile |
| 2 | connecting |
| 3 | connected |
| 4 | failed |
| 5 | *(retired: phone setup hotspot)* |

STREAM flags:

| Bit | Meaning |
|---|---|
| bit 0 DONE | generation is finished |
| bit 1 ERROR | the data is an error message |
| bit 2 TRUNCATED | the response hit 4096 bytes |
| bit 3 IDLE | no generation exists |

The calculator keeps reading until DONE is set.

### Transcripts (`CHAT_READ`)

A conversation is a flat byte stream. Each message starts with a role byte: `0x01` for user, `0x02` for assistant. The text runs until the next role byte or the end of the stream.

The calculator may read only the tail. It does this by starting at `total - its_buffer_size` and skipping to the first role byte.

### Text content

- The ESP32 sends printable ASCII plus `\n`.
- Before sending, it transliterates common Unicode (smart quotes, dashes, `×`, `÷`, `π`, `√`, `≤`, `≥`) to ASCII.
- It replaces anything else with `?`.
- The calculator renders any byte outside `0x20–0x7E` (other than `\n`) as `?`.

## Wake (provisional, not yet hardware-verified)

1. The calculator holds a UART BREAK (TX low) for 50 ms.
2. It then sends `HELLO` with retries for about 2 s, which covers ESP32 deep-sleep wake plus boot.
3. The ESP32 wakes on its RX GPIO (ext0/ext1 on GPIO4).

This depends on how calculator TX behaves when the calculator is off. That still has to be measured; see `docs/phase1-assessment.md` §4.

## Heartbeat

While the app is open and idle, it sends `PING` every 2 s. The ESP32 treats 10 s with no request as "app closed" and may go to sleep. On exit, the app sends `SLEEP`.
