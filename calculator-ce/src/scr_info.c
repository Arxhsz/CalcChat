/* System information: local link diagnostics plus the ESP32's SYSINFO. */
#include <stdio.h>
#include <string.h>
#include <ti/getcsc.h>
#include "app.h"
#include "screens.h"
#include "uart.h"
#include "ui.h"

#define INFO_MAX   32
#define KEY_COLS   15
#define VAL_X      (UI_MARGIN + (KEY_COLS + 1) * UI_CHAR_W)
#define VAL_COLS   ((UI_W - VAL_X - UI_MARGIN) / UI_CHAR_W)

typedef struct {
    char key[KEY_COLS + 1];
    char val[28];
    bool heading;
} info_t;

static info_t  info[INFO_MAX];
static uint8_t info_count;

static void add(const char *k, const char *v, bool heading)
{
    if (info_count >= INFO_MAX)
        return;
    info_t *e = &info[info_count++];
    strncpy(e->key, k, KEY_COLS);
    e->key[KEY_COLS] = '\0';
    strncpy(e->val, v, sizeof e->val - 1);
    e->val[sizeof e->val - 1] = '\0';
    e->heading = heading;
}

static void build(void)
{
    char v[28];
    const uart_stats_t *us = uart_stats();

    info_count = 0;
    add("CALCULATOR", "", true);
    add("App", APP_NAME " " APP_VERSION, false);
    snprintf(v, sizeof v, "v%u", CC_PROTO_VERSION);
    add("Protocol", v, false);
    {
        bool charging;
        uint8_t lvl = ui_battery_level(&charging);
        snprintf(v, sizeof v, "%u/4%s", lvl, charging ? " charging" : "");
        add("Battery", v, false);
    }
    add("Link", link_transport_name(), false);
    add("ESP32", g_link.up ? "responding" : "not responding", false);
    if (g_link.up) {
        snprintf(v, sizeof v, "%u.%u.%u", g_link.fw[0], g_link.fw[1],
                 g_link.fw[2]);
        add("Firmware", v, false);
        snprintf(v, sizeof v, "0x%04X", g_link.caps);
        add("Capabilities", v, false);
    }
    snprintf(v, sizeof v, "%u (~%lu bd)", g_cfg.uart_divisor,
             3000000UL / g_cfg.uart_divisor);
    add("UART divisor", v, false);
    snprintf(v, sizeof v, "%lu / %lu", (unsigned long)g_link_stats.requests,
             (unsigned long)g_link_stats.replies);
    add("Req / replies", v, false);
    snprintf(v, sizeof v, "%lu / %lu", (unsigned long)g_link_stats.retries,
             (unsigned long)g_link_stats.timeouts);
    add("Retry / timeout", v, false);
    snprintf(v, sizeof v, "%lu", (unsigned long)g_link_stats.crc_errors);
    add("CRC errors", v, false);
    snprintf(v, sizeof v, "%lu", (unsigned long)g_link_stats.remote_errors);
    add("ESP32 errors", v, false);
    snprintf(v, sizeof v, "%lu / %lu", (unsigned long)us->overruns,
             (unsigned long)us->framing_errors);
    add("Overrun / frame", v, false);

    if (!g_link.up)
        return;

    link_reply_t r;
    if (link_request(CC_SYSINFO, NULL, 0, &r) != LINK_OK)
        return;

    add("", "", false);
    add("ESP32", "", true);

    /* "key\tvalue\n" lines. */
    char key[KEY_COLS + 1], val[28];
    uint16_t i = 0;
    while (i < r.len && info_count < INFO_MAX) {
        uint8_t kn = 0, vn = 0;
        while (i < r.len && r.data[i] != '\t' && r.data[i] != '\n') {
            if (kn < KEY_COLS)
                key[kn++] = (char)r.data[i];
            i++;
        }
        key[kn] = '\0';
        if (i < r.len && r.data[i] == '\t')
            i++;
        while (i < r.len && r.data[i] != '\n') {
            if (vn < sizeof val - 1)
                val[vn++] = (char)r.data[i];
            i++;
        }
        val[vn] = '\0';
        if (i < r.len)
            i++;
        if (kn)
            add(key, val, false);
    }
}

void scr_info(void)
{
    uint16_t top = 0;
    const uint8_t rows = UI_BODY_H / 12;

    ui_busy("Collecting info...");
    build();

    for (;;) {
        ui_begin_frame();
        ui_header("System Info");
        for (uint8_t r = 0; r < rows && top + r < info_count; r++) {
            const info_t *e = &info[top + r];
            int y = UI_BODY_Y + 4 + r * 12;
            if (e->heading) {
                ui_text(UI_MARGIN, y, e->key, C_ACCENT);
            } else {
                ui_text(UI_MARGIN, y, e->key, C_MUTED);
                ui_text_n(VAL_X, y, e->val, VAL_COLS, C_TEXT);
            }
        }
        ui_softkeys("Back", "", "", "", "Refresh");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        if (k == sk_Yequ || k == sk_Clear)
            return;
        if (k == sk_Up && top)
            top--;
        if (k == sk_Down && top + rows < info_count)
            top++;
        if (k == sk_Graph || k == sk_Enter) {
            ui_busy("Collecting info...");
            build();
        }
    }
}
