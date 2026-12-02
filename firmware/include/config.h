// CalcChat firmware configuration.
#pragma once

#include <calcchat_protocol.h>

#define FW_NAME           "CalcChat"
#define FW_VERSION_MAJOR  0
#define FW_VERSION_MINOR  2
#define FW_VERSION_PATCH  1
#define FW_VERSION        "0.2.1"

// Which OTA image this build takes from the gateway (manifest variant).
#ifndef FW_VARIANT
#define FW_VARIANT        "calc"
#endif

// Calculator link. 115200 matches CE divisor 26 if the CE UART clock is
// 3 MHz (CEmu model). UNVERIFIED on hardware; change both sides together.
#ifndef CC_LINK_TILINK
#define CC_LINK_TILINK    0      // 1 = TI-84 Plus SE link port (env:se)
#endif
#ifndef CC_LINK_USB
#define CC_LINK_USB       0      // 1 = protocol over USB CDC (bench mode)
#endif
#define CALC_BAUD         115200
#define CALC_RX_BUFFER    2048

// Gateway. The token is stored in NVS (from pairing), never compiled in.
// The URL is not secret: builds bake in backend/.gateway-url as the default
// (tools/gw_url.py); NVS overrides it.
#ifndef CC_DEFAULT_GW_URL
#define CC_DEFAULT_GW_URL ""
#endif
#define GW_CONNECT_MS     10000
#define GW_FIRST_BYTE_MS  30000  // gateway itself times out at 25 s
#define GW_IDLE_MS        30000
#define GW_MAX_CHARS      4000   // calculator CC_MAX_RESPONSE is 4096

// Chat storage (LittleFS).
#define CHAT_MAX_CHATS    CC_MAX_SAVED_CHATS   // 20
#define CHAT_FILE_MAX     16384  // compact a transcript above this
#define CHAT_FILE_KEEP    12288  // ...down to this
#define CHAT_CONTEXT_MAX  12000  // chars of history sent to the gateway

// Wi-Fi.
#define WIFI_MAX_PROFILES CC_MAX_SAVED_NETS    // 10
#define WIFI_ATTEMPT_MS   12000
#define WIFI_RETRY_MS     30000

// Pairing and updates.
#define PAIR_POLL_MS      3000
#define PAIR_MAX_MS       (10UL * 60 * 1000)   // matches the gateway code TTL
#define OTA_CONFIRM_MS    60000  // new firmware must run this long to stay
#define OTA_LINK_IDLE_MS  15000  // abandon a link upload after this gap
#define FW_CHECK_FIRST_MS 60000  // first automatic check after Wi-Fi is up
#define FW_CHECK_EVERY_MS (10UL * 60 * 1000)   // then every 10 minutes
#define FW_STAGE_IDLE_MS  30000  // download in the background after this
                                 // long without a chat

// Power.
#define SLEEP_DEFAULT_MIN 5
#define WAKE_HELLO_MS     5000   // after a wake, sleep again if no HELLO
#ifndef CC_NO_SLEEP
#define CC_NO_SLEEP       0
#endif
