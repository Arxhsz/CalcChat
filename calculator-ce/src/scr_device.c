/* ESP32 management from Settings: pairing, firmware update, factory reset. */
#include <fileioc.h>
#include <graphx.h>
#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include "app.h"
#include "payload.h"
#include "screens.h"
#include "ui.h"

#define BAR_W 240
#define BAR_X ((UI_W - BAR_W) / 2)

static void progress_bar(int y, uint8_t pct, uint8_t color)
{
    gfx_SetColor(C_PANEL);
    gfx_FillRectangle(BAR_X, y, BAR_W, 6);
    gfx_SetColor(C_BORDER);
    gfx_Rectangle(BAR_X - 1, y - 1, BAR_W + 2, 8);
    if (pct > 100)
        pct = 100;
    if (pct) {
        gfx_SetColor(color);
        gfx_FillRectangle(BAR_X, y, BAR_W * pct / 100, 6);
    }
}

static bool need_link(void)
{
    if (app_ensure_link())
        return true;
    ui_message("ESP32 not responding", "Check the link, then try again.");
    return false;
}

/* ---- pairing ---------------------------------------------------------- */

typedef struct {
    uint8_t state;
    char code[12];
    char name[CC_MAX_TITLE + 1];
    char msg[64];
} pair_t;

static link_status_t pair_request(uint8_t action, pair_t *p, link_reply_t *r)
{
    link_status_t st = link_request(CC_PAIR, &action, 1, r);
    if (st != LINK_OK)
        return st;
    pr_t pr;
    pr_init(&pr, r->data, r->len);
    p->state = pr_u8(&pr);
    pr_str(&pr, p->code, sizeof p->code);
    pr_str(&pr, p->name, sizeof p->name);
    pr_str(&pr, p->msg, sizeof p->msg);
    return pr.err ? LINK_BAD_REPLY : LINK_OK;
}

void scr_pair(void)
{
    pair_t p = { 0 };
    link_reply_t r;
    link_status_t st;

    if (!need_link())
        return;

    ui_busy("Checking pairing...");
    st = pair_request(CC_PAIR_ACT_STATUS, &p, &r);
    if (st != LINK_OK) {
        ui_message("Pairing", link_error_text(st, &r));
        return;
    }
    if (p.state == CC_PAIR_PAIRED) {
        char body[128];
        snprintf(body, sizeof body, "Already paired as \"%s\". Pair again? "
                 "The old pairing stops working once you approve.",
                 p.name[0] ? p.name : "this calculator");
        if (!ui_confirm("Pair calculator", body))
            return;
    }

    ui_busy("Asking the gateway for a code...");
    st = pair_request(CC_PAIR_ACT_START, &p, &r);
    if (st != LINK_OK) {
        ui_message("Pairing failed", link_error_text(st, &r));
        return;
    }

    clock_t last = clock();
    for (;;) {
        ui_begin_frame();
        ui_header("Pair Calculator");
        int y = UI_BODY_Y + 10;

        if (p.state == CC_PAIR_WAITING && p.code[0]) {
            ui_text_center(y, "On your computer, open the gateway", C_MUTED);
            ui_text_center(y + 12, "dashboard (/admin) and approve:", C_MUTED);
            gfx_SetTextScale(3, 3);
            int w = (int)strlen(p.code) * 24;
            ui_text((UI_W - w) / 2, y + 40, p.code, C_ACCENT);
            gfx_SetTextScale(1, 1);
            ui_text_center(y + 84, "The code is valid for 10 minutes.", C_MUTED);
            ui_text_center(y + 110, "Waiting for approval...", C_WARN);
        } else if (p.state == CC_PAIR_REQUEST) {
            ui_text_center(y + 50, "Getting a code...", C_MUTED);
        } else if (p.state == CC_PAIR_PAIRED) {
            char line[56];
            ui_text_center(y + 40, "Paired!", C_ACCENT);
            snprintf(line, sizeof line, "This calculator is \"%s\".",
                     p.name[0] ? p.name : "paired");
            ui_text_center(y + 60, line, C_TEXT);
            ui_text_center(y + 84, "You can start chatting.", C_MUTED);
        } else {
            ui_text_center(y + 40, "Pairing did not finish", C_ERROR);
            ui_wrap(24, y + 60, (UI_W - 48) / UI_CHAR_W, 4,
                    p.msg[0] ? p.msg : "Try again.", C_TEXT);
        }

        bool waiting = p.state == CC_PAIR_WAITING || p.state == CC_PAIR_REQUEST;
        ui_softkeys(waiting ? "Cancel" : "Done", "", "", "", waiting ? "" : "Done");
        ui_end_frame();

        uint8_t k = ui_poll_key();
        if (k == sk_Yequ || k == sk_Clear || (!waiting && (k == sk_Graph || k == sk_Enter))) {
            if (waiting)
                pair_request(CC_PAIR_ACT_CANCEL, &p, &r);
            return;
        }
        if (waiting && TICKS_SINCE(last) > MS_TO_TICKS(1000)) {
            last = clock();
            st = pair_request(CC_PAIR_ACT_STATUS, &p, &r);
            if (st != LINK_OK && st != LINK_TIMEOUT) {
                p.state = CC_PAIR_FAILED;
                strncpy(p.msg, link_error_text(st, &r), sizeof p.msg - 1);
            }
        }
    }
}

/* ---- firmware update ---------------------------------------------------- */

typedef struct {
    uint8_t state, pct;
    char current[12], avail[12];
    char msg[64];
} fw_t;

static link_status_t fw_request(uint8_t action, fw_t *f, link_reply_t *r)
{
    link_status_t st = link_request(CC_FW_STATUS, &action, 1, r);
    if (st != LINK_OK)
        return st;
    pr_t pr;
    pr_init(&pr, r->data, r->len);
    f->state = pr_u8(&pr);
    f->pct = pr_u8(&pr);
    pr_str(&pr, f->current, sizeof f->current);
    pr_str(&pr, f->avail, sizeof f->avail);
    pr_str(&pr, f->msg, sizeof f->msg);
    return pr.err ? LINK_BAD_REPLY : LINK_OK;
}

/* After an install the ESP32 reboots: wait, then shake hands again. */
static void wait_for_reboot(fw_t *f)
{
    for (uint8_t i = 0; i < 12; i++) {
        ui_busy(i < 3 ? "Restarting the ESP32..." : "Reconnecting...");
        delay(1000);
        if (i >= 3 && app_connect() == LINK_OK) {
            snprintf(f->msg, sizeof f->msg, "Now running %u.%u.%u.",
                     g_link.fw[0], g_link.fw[1], g_link.fw[2]);
            snprintf(f->current, sizeof f->current, "%u.%u.%u",
                     g_link.fw[0], g_link.fw[1], g_link.fw[2]);
            f->state = CC_FW_CURRENT;
            return;
        }
    }
    f->state = CC_FW_FAILED;
    strcpy(f->msg, "ESP32 did not come back. Wait a minute, then Reconnect.");
}

void scr_update(void)
{
    fw_t f = { 0 };
    link_reply_t r;
    link_status_t st;

    if (!need_link())
        return;
    ui_busy("Checking for updates...");
    st = fw_request(CC_FW_ACT_CHECK, &f, &r);
    if (st != LINK_OK) {
        ui_message("ESP32 update", link_error_text(st, &r));
        return;
    }

    clock_t last = clock();
    for (;;) {
        bool busy = f.state == CC_FW_CHECKING || f.state == CC_FW_DOWNLOADING;
        bool can_install = f.state == CC_FW_AVAILABLE || f.state == CC_FW_STAGED;

        if (f.state == CC_FW_READY) {
            wait_for_reboot(&f);
            continue;
        }

        ui_begin_frame();
        ui_header("ESP32 Update");
        int y = UI_BODY_Y + 10;
        char line[48];
        snprintf(line, sizeof line, "Installed:  %s", f.current[0] ? f.current : "-");
        ui_text(UI_MARGIN + 8, y, line, C_TEXT);
        snprintf(line, sizeof line, "Latest:     %s", f.avail[0] ? f.avail : "-");
        ui_text(UI_MARGIN + 8, y + 14, line, C_TEXT);

        uint8_t color = f.state == CC_FW_FAILED ? C_ERROR :
                        can_install ? C_ACCENT : C_MUTED;
        ui_wrap(UI_MARGIN + 8, y + 40, UI_COLS - 2, 3, f.msg, color);
        if (f.state == CC_FW_DOWNLOADING) {
            progress_bar(y + 84, f.pct, C_ACCENT);
            snprintf(line, sizeof line, "%u%%", f.pct);
            ui_text_center(y + 96, line, C_MUTED);
            ui_text_center(y + 120, "Keep the calculator on.", C_WARN);
        }
        ui_text(UI_MARGIN, UI_FOOTER_Y - 26,
                "Updates are checked (SHA-256) before use,", C_MUTED);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 14,
                "and roll back if they fail to start.", C_MUTED);
        ui_softkeys("Back", "", "", busy ? "" : "Check", can_install ? "Install" : "");
        ui_end_frame();

        uint8_t k = ui_poll_key();
        if ((k == sk_Yequ || k == sk_Clear) && f.state != CC_FW_DOWNLOADING)
            return;
        if (k == sk_Trace && !busy)
            fw_request(CC_FW_ACT_CHECK, &f, &r);
        if ((k == sk_Graph || k == sk_Enter) && can_install) {
            char q[96];
            snprintf(q, sizeof q, f.state == CC_FW_STAGED ?
                     "Install ESP32 firmware %s now? It is already downloaded; "
                     "the ESP32 restarts in about 10 s." :
                     "Download and install ESP32 firmware %s now? "
                     "Chat is paused until it restarts.", f.avail);
            if (ui_confirm("Install update", q)) {
                st = fw_request(CC_FW_ACT_INSTALL, &f, &r);
                if (st != LINK_OK)
                    ui_message("Update failed", link_error_text(st, &r));
            }
        }
        if (busy && TICKS_SINCE(last) > MS_TO_TICKS(700)) {
            last = clock();
            st = fw_request(CC_FW_ACT_STATUS, &f, &r);
            if (st != LINK_OK && st != LINK_TIMEOUT) {
                f.state = CC_FW_FAILED;
                strncpy(f.msg, link_error_text(st, &r), sizeof f.msg - 1);
            }
        }
    }
}

/* ---- factory reset ------------------------------------------------------ */

bool scr_factory_reset(void)
{
    if (!ui_confirm("Factory reset",
                    "Erase everything: Wi-Fi networks, pairing and saved chats "
                    "on the ESP32, plus this app's settings?"))
        return false;
    if (!ui_confirm("Are you sure?",
                    "This cannot be undone. You will need to join Wi-Fi and "
                    "pair this calculator again."))
        return false;

    bool esp_ok = false;
    if (app_ensure_link()) {
        link_reply_t r;
        ui_busy("Erasing the ESP32...");
        esp_ok = link_request(CC_FACTORY_RESET, (const uint8_t *)"ERASE", 5, &r) == LINK_OK;
    }
    link_close();

    /* Local settings: delete the appvar and keep defaults this session. */
    ti_Delete(CONFIG_APPVAR);
    app_reset_config();

    ui_message("Factory reset",
               esp_ok ? "Done. The ESP32 is restarting. CalcChat will now close."
                      : "App settings erased. The ESP32 could not be reached, so "
                        "its data was NOT erased. CalcChat will now close.");
    return true;
}
