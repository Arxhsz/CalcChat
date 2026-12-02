#include <fileioc.h>
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "uart.h"

app_config_t g_cfg;
int8_t       g_rssi = -60;
bool         g_quit;
static bool  no_save;

static void defaults(void)
{
    g_cfg.magic = CONFIG_MAGIC;
    g_cfg.theme = THEME_DARK;
    g_cfg.link_mode = LINK_MODE_UART;
    g_cfg.uart_divisor = UART_DEFAULT_DIVISOR;
}

void app_reset_config(void)
{
    defaults();
    no_save = true;
}

void app_load_config(void)
{
    uint8_t h;
    app_config_t c;

    defaults();

    h = ti_Open(CONFIG_APPVAR, "r");
    if (!h)
        return;
    if (ti_Read(&c, sizeof c, 1, h) == 1 && c.magic == CONFIG_MAGIC) {
        if (c.theme <= THEME_LIGHT)
            g_cfg.theme = c.theme;
        if (c.link_mode <= LINK_MODE_DEMO)
            g_cfg.link_mode = c.link_mode;
        if (c.uart_divisor)
            g_cfg.uart_divisor = c.uart_divisor;
    }
    ti_Close(h);
}

void app_save_config(void)
{
    if (no_save)
        return;
    uint8_t h = ti_Open(CONFIG_APPVAR, "w");
    if (!h)
        return;
    ti_Write(&g_cfg, sizeof g_cfg, 1, h);
    ti_SetArchiveStatus(true, h);
    ti_Close(h);
}

link_status_t app_connect(void)
{
    uart_set_divisor(g_cfg.uart_divisor);
    if (!link_open(g_cfg.link_mode))
        return LINK_NOT_OPEN;
    return link_hello();
}

bool app_ensure_link(void)
{
    if (g_link.up)
        return true;
    if (!g_link.open || link_mode() != g_cfg.link_mode)
        return app_connect() == LINK_OK;
    return link_hello() == LINK_OK;
}

void app_tick(void)
{
    if (!g_link.open || !g_link.up)
        return;

    if (TICKS_SINCE(g_link.last_tx) < MS_TO_TICKS(CC_HEARTBEAT_MS))
        return;

    link_reply_t r;
    if (link_request(CC_PING, NULL, 0, &r) == LINK_OK && r.len >= 1) {
        g_link.wifi_state = r.data[0];
        g_link.flags = r.len >= 3 ? r.data[2] : 0;
        return;
    }

    if (TICKS_SINCE(g_link.last_ok) > MS_TO_TICKS(CC_LINK_TIMEOUT_MS))
        g_link.up = false;
}

const char *app_wifi_state_text(uint8_t state)
{
    switch (state) {
    case CC_WIFI_OFF:          return "Off";
    case CC_WIFI_NO_PROFILE:   return "Not set up";
    case CC_WIFI_CONNECTING:   return "Connecting";
    case CC_WIFI_CONNECTED:    return "Connected";
    case CC_WIFI_FAILED:       return "Failed";
    default:                   return "Unknown";
    }
}

const char *app_link_summary(void)
{
    static char s[40];

    if (!g_link.open)
        snprintf(s, sizeof s, "%s: closed", link_transport_name());
    else if (!g_link.up)
        snprintf(s, sizeof s, "%s: no ESP32", link_transport_name());
    else
        snprintf(s, sizeof s, "%s: fw %u.%u.%u", link_transport_name(),
                 g_link.fw[0], g_link.fw[1], g_link.fw[2]);
    return s;
}
