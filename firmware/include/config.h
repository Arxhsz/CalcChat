// CalcChat firmware configuration.
#pragma once

#include <calcchat_protocol.h>

#define FW_NAME           "CalcChat"
#define FW_VERSION_MAJOR  0
#define FW_VERSION_MINOR  1
#define FW_VERSION_PATCH  0
#define FW_VERSION        "0.1.0"

// Calculator link. 115200 matches CE divisor 26 if the CE UART clock is
// 3 MHz (CEmu model). UNVERIFIED on hardware; change both sides together.
#ifndef CC_LINK_USB
#define CC_LINK_USB       0      // 1 = protocol over USB CDC (bench mode)
#endif
#define CALC_BAUD         115200
#define CALC_RX_BUFFER    2048

// Gateway defaults; the URL and token are stored in NVS, never compiled in.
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
#define PROVISION_MAX_MS  (10UL * 60 * 1000)   // setup hotspot auto-off
#define PROVISION_LINGER_MS 20000              // keep AP after success

// Power.
#define SLEEP_DEFAULT_MIN 5
#define WAKE_HELLO_MS     5000   // after a wake, sleep again if no HELLO
#ifndef CC_NO_SLEEP
#define CC_NO_SLEEP       0
#endif
