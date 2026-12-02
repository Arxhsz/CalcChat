/* Startup splash and main menu. */
#include <stdio.h>
#include <string.h>
#include <graphx.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include "app.h"
#include "screens.h"
#include "uart.h"
#include "ui.h"

/* ---- splash ---------------------------------------------------------- */

#define BAR_W  200
#define BAR_H  6
#define BAR_X  ((UI_W - BAR_W) / 2)
#define BAR_Y  138

static uint8_t shown_pct;   /* what the bar currently shows */

static void draw_splash(uint8_t pct, const char *status, uint8_t status_color,
                        bool show_keys)
{
    ui_begin_frame();

    /* Wordmark: "Calc" in text colour, "Chat" in accent. */
    ui_text_scale(3);
    int w = 8 * 8 * 3;
    int x = (UI_W - w) / 2;
    ui_text(x, 58, "Calc", C_TEXT);
    ui_text(x + 4 * 24, 58, "Chat", C_ACCENT);
    ui_text_scale(1);
    ui_text_center(92, APP_TAGLINE, C_MUTED);

    /* Loading bar. */
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(BAR_X, BAR_Y, BAR_W, BAR_H);
    gfx_SetColor(C_BORDER);
    gfx_Rectangle(BAR_X - 1, BAR_Y - 1, BAR_W + 2, BAR_H + 2);
    int fill = BAR_W * pct / 100;
    if (fill) {
        gfx_SetColor(status_color == C_ERROR ? C_ERROR : C_ACCENT);
        gfx_FillRectangle(BAR_X, BAR_Y, fill, BAR_H);
    }

    ui_text_center(BAR_Y + 16, "by Arxhsz", C_MUTED);
    ui_wrap(24, BAR_Y + 40, (UI_W - 48) / UI_CHAR_W, 2, status, status_color);
    ui_text_center(show_keys ? UI_FOOTER_Y - 14 : UI_H - 18, "v" APP_VERSION, C_MUTED);

    if (show_keys)
        ui_softkeys("Exit", "Demo", "Offline", "", "Retry");
    ui_end_frame();
}

/* Animate the bar from where it is to `target` (about 180 ms max). */
static void splash_progress(uint8_t target, const char *status)
{
    if (target < shown_pct)
        shown_pct = target;
    while (shown_pct < target) {
        uint8_t step = (uint8_t)((target - shown_pct + 3) / 4);
        shown_pct += step ? step : 1;
        if (shown_pct > target)
            shown_pct = target;
        draw_splash(shown_pct, status, C_MUTED, false);
        delay(15);
    }
    draw_splash(shown_pct, status, C_MUTED, false);
}

bool scr_startup(void)
{
    char msg[80];
    const char *who = g_cfg.link_mode == LINK_MODE_DEMO ? "demo responder"
                                                         : "ESP32";
    shown_pct = 0;

    for (;;) {
        link_reply_t none = { 0 };
        link_status_t st;

        splash_progress(10, "Starting...");

        snprintf(msg, sizeof msg, "Opening link to %s...", who);
        splash_progress(25, msg);
        uart_set_divisor(g_cfg.uart_divisor);
        st = link_open(g_cfg.link_mode) ? LINK_TIMEOUT : LINK_NOT_OPEN;

        if (st != LINK_NOT_OPEN) {
            /* Each HELLO round can take ~1.2 s while the ESP32 wakes. */
            for (uint8_t round = 0; round < LINK_HELLO_ROUNDS; round++) {
                snprintf(msg, sizeof msg, round ? "Waking %s..." :
                         "Connecting to %s...", who);
                splash_progress((uint8_t)(40 + round * 25), msg);
                st = link_hello_attempt();
                if (st != LINK_TIMEOUT)
                    break;
            }
        }

        if (st == LINK_OK) {
            snprintf(msg, sizeof msg, "%s  Wi-Fi: %s", app_link_summary(),
                     app_wifi_state_text(g_link.wifi_state));
            splash_progress(100, msg);
            draw_splash(100, msg, C_ACCENT, false);
            delay(600);
            return true;
        }

        snprintf(msg, sizeof msg, "%s. Check wiring, or try demo mode.",
                 link_error_text(st, &none));
        draw_splash(shown_pct, msg, C_ERROR, true);

        for (;;) {
            uint8_t k = ui_wait_key();
            if (k == sk_Yequ || k == sk_Clear)
                return false;
            if (k == sk_Window) {
                g_cfg.link_mode = LINK_MODE_DEMO;
                who = "demo responder";
                break;
            }
            if (k == sk_Zoom)
                return true;
            if (k == sk_Graph || k == sk_Enter)
                break;
        }
        shown_pct = 0;
    }
}

static const char *const menu_items[] = {
    "New Chat",
    "Chat History",
    "Networks",
    "Settings",
    "System Info",
    "Exit",
};
#define MENU_COUNT  6u

/* ESP32 update: a box pops up over the menu once per version; after
 * "Later" a small notice box stays, and [trace] (Update) brings it back. */
static char upd_ver[12], upd_offered[12];

static bool update_ready(void)
{
    return g_link.up && (g_link.flags & CC_FLAG_UPDATE);
}

/* Ask about the update in a box. True if the user chose to install. */
static bool update_box(void)
{
    char cur[12], body[140];
    if (!fw_ready_version(upd_ver, sizeof upd_ver, cur, sizeof cur)) {
        upd_ver[0] = '\0';
        strcpy(upd_offered, "-");      /* don't ask again until it changes */
        return false;
    }
    strcpy(upd_offered, upd_ver);
    snprintf(body, sizeof body,
             "ESP32 firmware %s is ready (you have %s). Install it now? "
             "It takes about a minute. [del] skips this version.",
             upd_ver, cur);
    uint8_t a = ui_ask3("Update available", body,
                        "[enter] Install  [clear] Later", true);
    if (a == UI_THIRD) {
        /* Skip this version: the ESP32 stops offering it. */
        link_reply_t r;
        uint8_t act = CC_FW_ACT_SKIP;
        if (link_request(CC_FW_STATUS, &act, 1, &r) == LINK_OK)
            g_link.flags &= (uint8_t)~CC_FLAG_UPDATE;
        ui_message("Update skipped",
                   "You'll hear about the next version. To install this one "
                   "anyway: Settings > ESP32 firmware update.");
    }
    return a == UI_YES;
}

static const char *menu_label(uint16_t i, void *ctx, const char **right)
{
    static char num[4];
    (void)ctx;
    num[0] = (char)('1' + i);
    num[1] = '\0';
    *right = num;
    return menu_items[i];
}

/* Kicked by the server owner while the app was open? Then Rejoin. */
static void check_kicked(void)
{
    pair_info_t p;
    if (g_link.up && pair_info(&p) && p.state != CC_PAIR_PAIRED &&
        (p.flags & (CC_PAIR_FLAG_REMOVED | CC_PAIR_FLAG_BLOCKED)))
        scr_rejoin();
}

void scr_menu(void)
{
    uint16_t sel = 0, top = 0;
    bool check = false;          /* after a screen returns */

    for (;;) {
        if (check) {
            check = false;
            check_kicked();
        }
        char status[64];

        ui_begin_frame();
        uint16_t count = MENU_COUNT;
        if (sel >= count)
            sel = 0;
        ui_header(APP_NAME);
        ui_list(UI_BODY_Y + 4, (uint8_t)count, count, sel, &top,
                menu_label, NULL);

        bool upd = update_ready();
        if (!upd)
            upd_offered[0] = '\0';     /* installed or gone: ask about the next one */
        if (upd && upd_offered[0]) {
            /* "Later" was chosen: a small notice box, never in the way. */
            gfx_SetColor(C_PANEL);
            gfx_FillRectangle(UI_MARGIN, UI_FOOTER_Y - 70, UI_W - 2 * UI_MARGIN, 22);
            gfx_SetColor(C_ACCENT);
            gfx_Rectangle(UI_MARGIN, UI_FOOTER_Y - 70, UI_W - 2 * UI_MARGIN, 22);
            snprintf(status, sizeof status, "ESP32 update %s is ready.",
                     upd_ver[0] ? upd_ver : "");
            ui_text(UI_MARGIN + 8, UI_FOOTER_Y - 63, status, C_ACCENT);
        }
        snprintf(status, sizeof status, "%s", app_link_summary());
        ui_text(UI_MARGIN, UI_FOOTER_Y - 34, status,
                g_link.up ? C_MUTED : C_ERROR);
        snprintf(status, sizeof status, "Wi-Fi: %s",
                 g_link.up ? app_wifi_state_text(g_link.wifi_state) : "-");
        ui_text(UI_MARGIN, UI_FOOTER_Y - 22, status, C_MUTED);

        ui_softkeys("Quit", "", "", upd && upd_offered[0] ? "Update" : "", "Open");
        ui_end_frame();

        /* A new update: show the box over the menu (once per version). */
        if (upd && !upd_offered[0]) {
            if (update_box()) {
                scr_update_run(true);
                if (g_quit)
                    return;
            }
            continue;
        }

        /* Redraw if an update becomes ready while the menu is open. */
        uint8_t k;
        bool shown = update_ready();
        while (!(k = ui_poll_key()) && update_ready() == shown)
            ;
        if (!k)
            continue;
        int pick = -1;

        switch (k) {
        case sk_Up:
            sel = sel ? sel - 1 : count - 1;
            break;
        case sk_Down:
            sel = (uint16_t)((sel + 1) % count);
            break;
        case sk_Enter:
        case sk_Graph:
            pick = sel;
            break;
        case sk_Clear:
        case sk_Yequ:
            return;
        case sk_1: pick = 0; break;
        case sk_2: pick = 1; break;
        case sk_3: pick = 2; break;
        case sk_4: pick = 3; break;
        case sk_5: pick = 4; break;
        case sk_6: pick = 5; break;
        case sk_Trace:               /* "Update" soft key */
            if (upd && upd_offered[0] && update_box()) {
                scr_update_run(true);
                if (g_quit)
                    return;
            }
            continue;
        default:
            break;
        }

        if (pick < 0)
            continue;
        sel = (uint16_t)pick;

        switch (pick) {
        case 0: scr_chat(0, NULL); break;
        case 1: scr_history();     break;
        case 2: scr_networks();    break;
        case 3: scr_settings();    break;
        case 4: scr_info();        break;
        default: return;
        }
        check = true;
        if (g_quit)
            return;
    }
}
