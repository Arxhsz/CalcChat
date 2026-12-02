#ifndef CC_CONFIG_H
#define CC_CONFIG_H

#include <stdint.h>
#include <time.h>

#define APP_NAME            "CalcChat"
#define APP_VERSION         "0.2.0"
#define APP_TAGLINE         "Intelligence. Built in."

/* Settings appvar (fileioc). 8 chars max. */
#define CONFIG_APPVAR       "CCHATCFG"
#define CONFIG_MAGIC        0xCC01u

/* Local chat buffer. Older messages are dropped when it fills. */
#define TRANSCRIPT_MAX      6144u
#define TRANSCRIPT_LINES    800u

/*
 * Hardware UART defaults.
 * Divisor 26 is ~115385 baud if the UART clock is 3 MHz with no x16
 * prescaler, as CEmu models it. UNVERIFIED on real hardware; the divisor
 * can be changed from Settings.
 */
#define UART_DEFAULT_DIVISOR 26u

/* Local role marker for errors shown in the transcript (never sent). */
#define ROLE_LOCAL_ERROR    0x03u

/* clock() runs at 32768 Hz on the CE. */
#define MS_TO_TICKS(ms)     ((uint32_t)(ms) * 32768UL / 1000UL)
#define ELAPSED_MS(start)   ((uint32_t)((clock() - (start)) * 1000UL / 32768UL))
#define TICKS_SINCE(start)  ((uint32_t)(clock() - (start)))

enum theme_id {
    THEME_DARK  = 0,
    THEME_LIGHT = 1
};

enum link_mode {
    LINK_MODE_UART = 0, /* ESP32 over the internal UART */
    LINK_MODE_DEMO = 1  /* built-in simulated ESP32     */
};

typedef struct {
    uint16_t magic;
    uint8_t  theme;
    uint8_t  link_mode;
    uint16_t uart_divisor;
} app_config_t;

#endif
