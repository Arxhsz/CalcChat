/*
 * CalcChat link protocol, version 1.
 *
 * Shared between the calculator applications (C, ez80-clang) and the
 * ESP32 firmware (C++). Keep this header dependency-free: constants,
 * plain structs of bytes, and the CRC routine only.
 *
 * Full specification: docs/protocol.md
 */
#ifndef CALCCHAT_PROTOCOL_H
#define CALCCHAT_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>

#define CC_PROTO_VERSION      1u

/* ---- Framing --------------------------------------------------------- */

#define CC_SOF                0xA5u
#define CC_HEADER_LEN         6u    /* SOF VER TYPE SEQ LEN_LO LEN_HI       */
#define CC_CRC_LEN            2u
#define CC_MAX_PAYLOAD        600u  /* fits a 512-char prompt + fields     */
#define CC_MAX_FRAME          (CC_HEADER_LEN + CC_MAX_PAYLOAD + CC_CRC_LEN)

/* Responses use the request type with the high bit set. */
#define CC_RESPONSE(t)        ((uint8_t)((t) | 0x80u))

/* ---- Limits (provisional, see docs/protocol.md) ---------------------- */

#define CC_MAX_PROMPT         512u
#define CC_MAX_RESPONSE       4096u
#define CC_CHUNK_SIZE         128u
#define CC_MAX_TITLE          32u
#define CC_MAX_SSID           32u
#define CC_MAX_WIFI_PASS      63u
#define CC_MAX_SAVED_CHATS    20u
#define CC_MAX_SAVED_NETS     10u
#define CC_CHAT_PAGE_SIZE     8u

#define CC_POLL_MS            150u
#define CC_HEARTBEAT_MS       2000u
#define CC_LINK_TIMEOUT_MS    10000u
#define CC_REPLY_TIMEOUT_MS   400u  /* per attempt, calculator side       */
#define CC_RETRIES            3u

/* ---- Request types (calculator -> ESP32) ----------------------------- */

enum cc_type {
    /* session */
    CC_HELLO         = 0x01, /* u8 proto, u8 model, str app_version      */
    CC_PING          = 0x02, /* (empty) -> u8 wifi, u8 busy, u8 flags      */
    CC_SLEEP         = 0x03, /* (empty)                                    */
    CC_SYSINFO       = 0x04, /* (empty) -> "key\tvalue\n" text lines        */
    CC_FACTORY_RESET = 0x05, /* "ERASE" -> reply, then erase + reboot      */

    /* network */
    CC_NET_STATUS    = 0x10,
    CC_NET_SCAN      = 0x11, /* u8 start(1)/poll(0)                        */
    CC_NET_SAVED     = 0x12,
    CC_NET_FORGET    = 0x13, /* u8 index                                   */
    /* 0x14 was NET_PROVISION (phone hotspot); retired, do not reuse.      */
    CC_NET_CONNECT   = 0x15, /* lstr ssid, lstr password                   */
    CC_PAIR          = 0x16, /* u8 action (CC_PAIR_ACT_*)                  */

    /* chats */
    CC_CHAT_LIST     = 0x20, /* u8 page                                    */
    CC_CHAT_READ     = 0x21, /* u16 id, u16 offset                         */
    CC_CHAT_RENAME   = 0x22, /* u16 id, lstr title                         */
    CC_CHAT_DELETE   = 0x23, /* u16 id                                     */

    /* generation */
    CC_PROMPT        = 0x30, /* u16 chat_id (0 = new chat), text...        */
    CC_STREAM        = 0x31, /* u16 offset                                 */
    CC_CANCEL        = 0x32, /* (empty)                                    */

    /* settings */
    CC_SETTING_GET   = 0x40, /* u8 key                                     */
    CC_SETTING_SET   = 0x41, /* u8 key, text value                         */

    /* ESP32 firmware update */
    CC_FW_STATUS     = 0x50, /* u8 action (CC_FW_ACT_*)                    */
    CC_FW_BEGIN      = 0x52, /* u32 size, 32 B sha256: start a link upload  */
    CC_FW_DATA       = 0x53, /* u32 offset, data... (<= CC_FW_BLOCK bytes)  */
    CC_FW_END        = 0x54, /* (empty): verify, activate, reboot           */
    CC_FW_ABORT      = 0x55, /* (empty)                                    */

    CC_ERROR         = 0xFF  /* response only: u8 code, text message       */
};

/* HELLO model byte */
enum cc_model {
    CC_MODEL_CE = 1,
    CC_MODEL_SE = 2,
    CC_MODEL_HOST = 3   /* desktop bridge app (CalcChat Bridge for Mac) */
};

/* HELLO response capability bits */
#define CC_CAP_WIFI           0x0001u
#define CC_CAP_CHAT_STORE     0x0002u
#define CC_CAP_STREAMING      0x0004u
/* 0x0008 was CC_CAP_PROVISION (retired) */
#define CC_CAP_OTA            0x0010u /* FW_STATUS / FW_BEGIN..END     */
#define CC_CAP_PAIRING        0x0020u /* PAIR                            */
#define CC_CAP_FACTORY_RESET  0x0040u
#define CC_CAP_DEMO           0x8000u /* responder is a simulator          */

/* Wi-Fi state byte (HELLO / PING / NET_STATUS responses) */
enum cc_wifi_state {
    CC_WIFI_OFF          = 0,
    CC_WIFI_NO_PROFILE   = 1,
    CC_WIFI_CONNECTING   = 2,
    CC_WIFI_CONNECTED    = 3,
    CC_WIFI_FAILED       = 4,
    CC_WIFI_PROVISIONING = 5    /* retired; never sent by current firmware */
};

/* PAIR: action byte, and the response
 *   u8 state, str code, str device_name, str message, u8 flags
 * flags (trailing; absent from older firmware = 0):
 *   CC_PAIR_FLAG_KEY        this ESP32 has the server's enrollment key, so
 *                           REGISTER needs only a name (send an empty PIN)
 *   CC_PAIR_FLAG_REMOVED    the server owner removed this calculator; the
 *                           token is gone and REGISTER rejoins
 *   CC_PAIR_FLAG_BLOCKED    the owner blocked it; REGISTER is refused
 *   CC_PAIR_FLAG_NAME_TAKEN the last REGISTER failed: another calculator
 *                           already has that name */
enum cc_pair_action {
    CC_PAIR_ACT_STATUS = 0,
    CC_PAIR_ACT_START  = 1,   /* get a code from the gateway             */
    CC_PAIR_ACT_CANCEL = 2,   /* stop waiting for approval               */
    CC_PAIR_ACT_FORGET = 3,   /* delete this device's token              */
    CC_PAIR_ACT_REGISTER = 4  /* + lstr name, lstr setup PIN (empty = use
                                 the enrollment key): the ESP32 registers
                                 itself with the gateway                  */
};
#define CC_SETUP_PIN_LEN      8u
#define CC_PAIR_FLAG_KEY      0x01u   /* has the enrollment key             */
#define CC_PAIR_FLAG_REMOVED  0x02u   /* the owner removed it: rejoin        */
#define CC_PAIR_FLAG_BLOCKED  0x04u   /* the owner blocked it: can't rejoin  */
#define CC_PAIR_FLAG_NAME_TAKEN 0x08u /* last register failed: name in use   */
enum cc_pair_state {
    CC_PAIR_NONE      = 0,    /* no token                                */
    CC_PAIR_REQUEST   = 1,    /* asking the gateway for a code           */
    CC_PAIR_WAITING   = 2,    /* code shown, waiting for approval        */
    CC_PAIR_PAIRED    = 3,
    CC_PAIR_FAILED    = 4     /* message says why                        */
};

/* FW_STATUS: action byte, and the response
 *   u8 state, u8 percent, str current, str available, str message */
enum cc_fw_action {
    CC_FW_ACT_STATUS  = 0,
    CC_FW_ACT_CHECK   = 1,    /* ask the gateway for the latest version  */
    CC_FW_ACT_INSTALL = 2,    /* download + install the available one    */
    CC_FW_ACT_SKIP    = 3     /* "skip this version": automatic checks stop
                                 offering it (a manual check still shows it) */
};
enum cc_fw_state {
    CC_FW_IDLE        = 0,
    CC_FW_CHECKING    = 1,
    CC_FW_CURRENT     = 2,    /* already up to date                      */
    CC_FW_AVAILABLE   = 3,
    CC_FW_DOWNLOADING = 4,    /* network download or link upload         */
    CC_FW_READY       = 5,    /* verified; rebooting into it             */
    CC_FW_FAILED      = 6,
    CC_FW_STAGED      = 7     /* downloaded + verified in the background;
                                 FW_ACT_INSTALL activates it (~10 s)      */
};

/* Extra trailing byte in HELLO and PING responses (older apps ignore it). */
#define CC_FLAG_UPDATE        0x01u /* an ESP32 firmware update is ready  */
#define CC_FW_BLOCK           512u  /* max data bytes per FW_DATA         */

/* NET_SCAN response status byte */
enum cc_scan_state {
    CC_SCAN_DONE    = 0,
    CC_SCAN_RUNNING = 1,
    CC_SCAN_FAILED  = 2
};

/* STREAM response flag bits */
#define CC_STREAM_DONE        0x01u
#define CC_STREAM_ERROR       0x02u /* chunk holds an error message        */
#define CC_STREAM_TRUNCATED   0x04u /* response hit CC_MAX_RESPONSE        */
#define CC_STREAM_IDLE        0x08u /* no generation exists                */

/* Transcript role markers inside CHAT_READ data */
#define CC_ROLE_USER          0x01u
#define CC_ROLE_ASSISTANT     0x02u

/* SETTING keys */
enum cc_setting {
    CC_SET_MODEL         = 1, /* current model label                       */
    CC_SET_MODEL_OPTIONS = 2, /* read-only, '\n'-separated labels          */
    CC_SET_SLEEP_MIN     = 3, /* idle minutes before ESP32 deep sleep      */
    CC_SET_STREAMING     = 4  /* "1" / "0"                                 */
};

/* ERROR codes */
enum cc_error {
    CC_ERR_BAD_FRAME    = 1,
    CC_ERR_UNKNOWN_TYPE = 2,
    CC_ERR_BAD_PAYLOAD  = 3,
    CC_ERR_BUSY         = 4,
    CC_ERR_NO_WIFI      = 5,
    CC_ERR_AI           = 6,
    CC_ERR_QUOTA        = 7,
    CC_ERR_NOT_FOUND    = 8,
    CC_ERR_STORAGE      = 9,
    CC_ERR_VERSION      = 10,
    CC_ERR_NOT_PAIRED   = 11,
    CC_ERR_UPDATE       = 12
};

/* ---- CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection) ---- */

static inline uint16_t cc_crc16_update(uint16_t crc, uint8_t byte)
{
    crc ^= (uint16_t)byte << 8;
    for (uint8_t i = 0; i < 8; i++)
        crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                              : (uint16_t)(crc << 1);
    return crc;
}

static inline uint16_t cc_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    while (len--)
        crc = cc_crc16_update(crc, *data++);
    return crc;
}

#endif /* CALCCHAT_PROTOCOL_H */
