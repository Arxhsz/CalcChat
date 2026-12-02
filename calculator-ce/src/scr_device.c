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

/* ---- registration (name + setup PIN) ------------------------------------ */

/* Ask the ESP32 to register itself with the gateway. Waits for the result.
 * On failure, msg holds the reason (e.g. wrong PIN, tries left). */
bool pair_register(const char *name, const char *pin, char *msg, uint16_t cap)
{
    uint8_t pl[CC_MAX_TITLE + 16];
    pw_t w;
    link_reply_t r;

    pw_init(&w, pl, sizeof pl);
    pw_u8(&w, CC_PAIR_ACT_REGISTER);
    pw_lstr(&w, name);
    pw_lstr(&w, pin);
    link_status_t st = link_request(CC_PAIR, pl, w.len, &r);
    memset(pl, 0, sizeof pl);
    if (st != LINK_OK) {
        strncpy(msg, link_error_text(st, &r), cap - 1);
        msg[cap - 1] = '\0';
        return false;
    }
    clock_t t0 = clock();
    while (TICKS_SINCE(t0) < MS_TO_TICKS(20000)) {
        uint8_t act = CC_PAIR_ACT_STATUS;
        delay(500);
        if (link_request(CC_PAIR, &act, 1, &r) != LINK_OK)
            continue;
        pr_t pr;
        pr_init(&pr, r.data, r.len);
        uint8_t state = pr_u8(&pr);
        char code[12];
        pr_str(&pr, code, sizeof code);
        pr_str(&pr, code, sizeof code);   /* device name (unused here) */
        pr_str(&pr, msg, cap);
        if (state == CC_PAIR_PAIRED)
            return true;
        if (state == CC_PAIR_FAILED || state == CC_PAIR_NONE)
            return false;
    }
    strncpy(msg, "The server did not answer. Try again.", cap - 1);
    msg[cap - 1] = '\0';
    return false;
}

/* The ESP32's setup state: state, name, message and CC_PAIR_FLAG_* (the
 * flags byte is absent on older firmware: 0). False if it can't be read. */
bool pair_info(pair_info_t *p)
{
    link_reply_t r;
    uint8_t act = CC_PAIR_ACT_STATUS;
    memset(p, 0, sizeof *p);
    if (link_request(CC_PAIR, &act, 1, &r) != LINK_OK)
        return false;
    pr_t pr;
    char skip[12];
    pr_init(&pr, r.data, r.len);
    p->state = pr_u8(&pr);
    pr_str(&pr, skip, sizeof skip);
    pr_str(&pr, p->name, sizeof p->name);
    pr_str(&pr, p->msg, sizeof p->msg);
    if (pr.err)
        return false;
    if (pr.pos < r.len)
        p->flags = pr_u8(&pr);
    return true;
}

bool pair_has_key(void)
{
    pair_info_t p;
    return pair_info(&p) && (p.flags & CC_PAIR_FLAG_KEY);
}

/* Paired state from the ESP32 (false if it can't be read). */
bool pair_is_done(void)
{
    link_reply_t r;
    uint8_t act = CC_PAIR_ACT_STATUS;
    return link_request(CC_PAIR, &act, 1, &r) == LINK_OK && r.len &&
           r.data[0] == CC_PAIR_PAIRED;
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

/* After an install the ESP32 reboots: wait, then shake hands again.
 * Each step redraws a clean screen (no boxes stacked on the old one). */
static void restart_frame(const char *line1, const char *line2, uint8_t step)
{
    ui_begin_frame();
    ui_header("ESP32 Update");
    ui_text_center(UI_BODY_Y + 50, line1, C_TEXT);
    ui_text_center(UI_BODY_Y + 66, line2, C_MUTED);
    progress_bar(UI_BODY_Y + 92, (uint8_t)(step * 100 / 12), C_ACCENT);
    ui_text_center(UI_BODY_Y + 120, "Keep the calculator on.", C_WARN);
    ui_softkeys("", "", "", "", "");
    ui_end_frame();
}

static void wait_for_reboot(fw_t *f)
{
    for (uint8_t i = 0; i < 12; i++) {
        restart_frame(i < 3 ? "Installed. Restarting the ESP32..." : "Reconnecting to the ESP32...",
                      "This takes about 10 seconds.", i);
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

/* Version the ESP32 has ready to install ("" if none or unknown). */
bool fw_ready_version(char *ver, uint8_t cap, char *cur, uint8_t cur_cap)
{
    fw_t f = { 0 };
    link_reply_t r;
    if (fw_request(CC_FW_ACT_STATUS, &f, &r) != LINK_OK ||
        (f.state != CC_FW_AVAILABLE && f.state != CC_FW_STAGED))
        return false;
    strncpy(ver, f.avail, cap - 1);
    ver[cap - 1] = '\0';
    strncpy(cur, f.current, cur_cap - 1);
    cur[cur_cap - 1] = '\0';
    return ver[0] != '\0';
}

void scr_update(void)
{
    scr_update_run(false);
}

/* The update screen. With install_now (the user already said yes in the
 * update box) the install starts right away. */
void scr_update_run(bool install_now)
{
    fw_t f = { 0 };
    link_reply_t r;
    link_status_t st;

    if (!need_link())
        return;
    ui_busy(install_now ? "Starting the update..." : "Checking for updates...");
    st = fw_request(install_now ? CC_FW_ACT_INSTALL : CC_FW_ACT_CHECK, &f, &r);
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
                "Each update is SHA-256 checked and", C_MUTED);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 14,
                "rolls back if it fails to start.", C_MUTED);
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
