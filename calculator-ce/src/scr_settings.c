/* Settings: local (theme, link, UART divisor) and ESP32-side values. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ti/getcsc.h>
#include "app.h"
#include "payload.h"
#include "screens.h"
#include "uart.h"
#include "ui.h"

enum {
    S_THEME,
    S_LINK,
    S_MODEL,
    S_STREAMING,
    S_SLEEP,
    S_DIVISOR,
    S_PAIR,
    S_UPDATE,
    S_BRIDGE,
    S_RECONNECT,
    S_FACTORY,
    S_SELFTEST,
    S_EXT_LOOP,
    S_TX_TOGGLE,
    S_COUNT
};

/* Rows that fit above the footnote; the list scrolls beyond that. */
#define LIST_Y     (UI_BODY_Y + 4)
#define LIST_ROWS  ((UI_FOOTER_Y - 18 - LIST_Y) / UI_ROW_H)

static const uint16_t divisors[] = { 13, 26, 52, 104 };

static char model[24];
static char model_options[96];
static char streaming[4];
static char sleep_min[6];

static bool setting_get(uint8_t key, char *out, uint16_t cap)
{
    link_reply_t r;
    out[0] = '\0';
    if (!g_link.up || link_request(CC_SETTING_GET, &key, 1, &r) != LINK_OK)
        return false;
    uint16_t n = r.len > 1 ? r.len - 1 : 0;
    if (n >= cap)
        n = cap - 1;
    memcpy(out, r.data + 1, n);
    out[n] = '\0';
    return true;
}

static bool setting_set(uint8_t key, const char *value, char *out, uint16_t cap)
{
    uint8_t pl[40];
    pw_t w;
    link_reply_t r;

    pw_init(&w, pl, sizeof pl);
    pw_u8(&w, key);
    pw_text(&w, value);
    link_status_t st = link_request(CC_SETTING_SET, pl, w.len, &r);
    if (st != LINK_OK) {
        ui_message("Setting not saved", link_error_text(st, &r));
        return false;
    }
    uint16_t n = r.len > 1 ? r.len - 1 : 0;
    if (n >= cap)
        n = cap - 1;
    memcpy(out, r.data + 1, n);
    out[n] = '\0';
    return true;
}

static void load_remote(void)
{
    setting_get(CC_SET_MODEL, model, sizeof model);
    setting_get(CC_SET_MODEL_OPTIONS, model_options, sizeof model_options);
    setting_get(CC_SET_STREAMING, streaming, sizeof streaming);
    setting_get(CC_SET_SLEEP_MIN, sleep_min, sizeof sleep_min);
}

static const char *label(uint16_t i, void *ctx, const char **right)
{
    static char val[28];
    (void)ctx;
    *right = val;
    val[0] = '\0';

    switch (i) {
    case S_THEME:
        strcpy(val, g_cfg.theme == THEME_LIGHT ? "Light" : "Dark");
        return "Theme";
    case S_LINK:
        strcpy(val, g_cfg.link_mode == LINK_MODE_DEMO ? "Demo" : "ESP32 UART");
        return "Connection";
    case S_MODEL:
        strcpy(val, model[0] ? model : "-");
        return "AI model";
    case S_STREAMING:
        strcpy(val, !streaming[0] ? "-" : streaming[0] == '1' ? "On" : "Off");
        return "Streaming";
    case S_SLEEP:
        if (sleep_min[0])
            snprintf(val, sizeof val, "%s min", sleep_min);
        else
            strcpy(val, "-");
        return "ESP32 sleep after";
    case S_DIVISOR:
        snprintf(val, sizeof val, "%u (~%lu bd)", g_cfg.uart_divisor,
                 3000000UL / g_cfg.uart_divisor);
        return "UART divisor";
    case S_PAIR:
        *right = NULL;
        return "Set up again (Wi-Fi, name)";
    case S_UPDATE:
        *right = NULL;
        return "ESP32 firmware update";
    case S_BRIDGE:
        *right = NULL;
        return "USB bridge (Mac app)";
    case S_RECONNECT:
        *right = NULL;
        return "Reconnect ESP32";
    case S_FACTORY:
        *right = NULL;
        return "Factory reset";
    case S_SELFTEST:
        *right = NULL;
        return "UART internal self-test";
    case S_EXT_LOOP:
        *right = NULL;
        return "UART pad loopback test";
    case S_TX_TOGGLE:
        *right = NULL;
        return "TX pad meter test";
    default:
        return "";
    }
}

/* Pick the option after `current` in a '\n'-separated list. */
static void next_option(const char *list, const char *current, char *out,
                        uint16_t cap)
{
    const char *first = list, *p = list;
    bool take_next = false;

    out[0] = '\0';
    while (*p) {
        const char *e = strchr(p, '\n');
        uint16_t n = e ? (uint16_t)(e - p) : (uint16_t)strlen(p);
        if (take_next) {
            if (n >= cap)
                n = cap - 1;
            memcpy(out, p, n);
            out[n] = '\0';
            return;
        }
        if (strlen(current) == n && !strncmp(p, current, n))
            take_next = true;
        p += n;
        if (*p == '\n')
            p++;
    }
    /* Wrap to the first option. */
    const char *e = strchr(first, '\n');
    uint16_t n = e ? (uint16_t)(e - first) : (uint16_t)strlen(first);
    if (n >= cap)
        n = cap - 1;
    memcpy(out, first, n);
    out[n] = '\0';
}

static void reconnect(void)
{
    ui_busy("Connecting...");
    link_reply_t none = { 0 };
    link_status_t st = app_connect();
    if (st == LINK_OK) {
        load_remote();
        ui_message("Connected", app_link_summary());
    } else {
        ui_message("Not connected", link_error_text(st, &none));
    }
}

static void activate(uint16_t i)
{
    char buf[28];

    switch (i) {
    case S_THEME:
        g_cfg.theme = g_cfg.theme == THEME_LIGHT ? THEME_DARK : THEME_LIGHT;
        ui_set_theme(g_cfg.theme);
        break;

    case S_LINK:
        g_cfg.link_mode = g_cfg.link_mode == LINK_MODE_DEMO ? LINK_MODE_UART
                                                            : LINK_MODE_DEMO;
        model[0] = streaming[0] = sleep_min[0] = '\0';
        reconnect();
        break;

    case S_MODEL:
        if (!model_options[0]) {
            ui_message("AI model", "No model list from the ESP32.");
            break;
        }
        next_option(model_options, model, buf, sizeof buf);
        setting_set(CC_SET_MODEL, buf, model, sizeof model);
        break;

    case S_STREAMING:
        if (!streaming[0])
            break;
        setting_set(CC_SET_STREAMING, streaming[0] == '1' ? "0" : "1",
                    streaming, sizeof streaming);
        break;

    case S_SLEEP: {
        static const char *const opts[] = { "1", "2", "5", "10", "30" };
        if (!sleep_min[0])
            break;
        uint8_t next = 0;
        for (uint8_t j = 0; j < 5; j++)
            if (!strcmp(sleep_min, opts[j]))
                next = (uint8_t)((j + 1) % 5);
        setting_set(CC_SET_SLEEP_MIN, opts[next], sleep_min, sizeof sleep_min);
        break;
    }

    case S_DIVISOR: {
        uint8_t next = 1;
        for (uint8_t j = 0; j < 4; j++)
            if (divisors[j] == g_cfg.uart_divisor)
                next = (uint8_t)((j + 1) % 4);
        g_cfg.uart_divisor = divisors[next];
        uart_set_divisor(g_cfg.uart_divisor);
        if (g_cfg.link_mode == LINK_MODE_UART)
            reconnect();
        break;
    }

    case S_RECONNECT:
        reconnect();
        break;

    case S_PAIR:
        scr_setup(false);
        break;

    case S_UPDATE:
        scr_update();
        break;

    case S_BRIDGE:
        scr_bridge();
        break;

    case S_FACTORY:
        if (scr_factory_reset())
            g_quit = true;
        break;

    case S_SELFTEST: {
        char out[64];
        ui_busy("Testing UART...");
        uart_set_divisor(g_cfg.uart_divisor);
        uart_loopback_test(true, out, sizeof out);
        ui_message("UART internal test", out);
        break;
    }

    case S_EXT_LOOP: {
        char out[64];
        if (!ui_confirm("UART pad loopback",
                        "Needs the TX pad wired to the RX pad through 1 kOhm, "
                        "with no ESP32 attached. Run it?"))
            break;
        ui_busy("Testing TX -> RX pads...");
        uart_set_divisor(g_cfg.uart_divisor);
        uart_loopback_test(false, out, sizeof out);
        ui_message("UART pad loopback", out);
        break;
    }

    case S_TX_TOGGLE:
        if (!ui_confirm("TX pad meter test",
                        "Put a meter on the TX pad. It goes low (0 V) for "
                        "2 s, then idle (high) for 2 s, 4 times. Start?"))
            break;
        ui_busy("TX: 2 s low / 2 s high x4...");
        if (!uart_toggle_tx(4, 2000))
            ui_message("TX pad meter test", "FAIL: UART not responding");
        else
            ui_message("TX pad meter test", "Done. TX is back to idle.");
        break;
    }
}

void scr_settings(void)
{
    uint16_t sel = 0, top = 0;

    model[0] = model_options[0] = streaming[0] = sleep_min[0] = '\0';
    if (g_link.up) {
        ui_busy("Reading settings...");
        load_remote();
    }

    for (;;) {
        ui_begin_frame();
        ui_header("Settings");
        ui_list(LIST_Y, LIST_ROWS, S_COUNT, sel, &top, label, NULL);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 14,
                "Divisor/baud are unverified on hardware.", C_MUTED);
        ui_softkeys("Back", "", "", "", "Change");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        switch (k) {
        case sk_Yequ:
        case sk_Clear:
            return;
        case sk_Up:
            sel = sel ? sel - 1 : S_COUNT - 1;
            break;
        case sk_Down:
            sel = (sel + 1) % S_COUNT;
            break;
        case sk_Enter:
        case sk_Graph:
        case sk_Right:
            activate(sel);
            if (g_quit)
                return;
            break;
        default:
            break;
        }
    }
}
