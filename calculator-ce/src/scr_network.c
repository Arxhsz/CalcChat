/* Network manager: status, saved profiles, scan + connect, phone setup. */
#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include <ti/getcsc.h>
#include "app.h"
#include "payload.h"
#include "screens.h"
#include "ui.h"

typedef struct {
    char    ssid[CC_MAX_SSID + 1];
    int8_t  rssi;
    uint8_t secure;
    uint8_t index;
} net_t;

static net_t   saved_nets[CC_MAX_SAVED_NETS];
static uint8_t saved_count;
static net_t   scan_nets[16];
static uint8_t scan_count;

static uint8_t st_state;
static char    st_ssid[CC_MAX_SSID + 1];
static char    st_ip[20];

static bool fetch_status(void)
{
    link_reply_t r;
    if (link_request(CC_NET_STATUS, NULL, 0, &r) != LINK_OK)
        return false;
    pr_t pr;
    pr_init(&pr, r.data, r.len);
    st_state = pr_u8(&pr);
    g_rssi = pr_i8(&pr);
    pr_str(&pr, st_ssid, sizeof st_ssid);
    pr_str(&pr, st_ip, sizeof st_ip);
    g_link.wifi_state = st_state;
    return !pr.err;
}

static bool fetch_saved(void)
{
    link_reply_t r;
    saved_count = 0;
    if (link_request(CC_NET_SAVED, NULL, 0, &r) != LINK_OK)
        return false;
    pr_t pr;
    pr_init(&pr, r.data, r.len);
    uint8_t n = pr_u8(&pr);
    for (uint8_t i = 0; i < n && saved_count < CC_MAX_SAVED_NETS; i++) {
        net_t *s = &saved_nets[saved_count];
        s->index = pr_u8(&pr);
        (void)pr_u8(&pr); /* priority */
        pr_lstr(&pr, s->ssid, sizeof s->ssid);
        if (pr.err)
            break;
        saved_count++;
    }
    return true;
}

static const char *saved_label(uint16_t i, void *ctx, const char **right)
{
    (void)ctx;
    *right = (!strcmp(saved_nets[i].ssid, st_ssid) &&
              st_state == CC_WIFI_CONNECTED) ? "active" : NULL;
    return saved_nets[i].ssid;
}

static const char *scan_label(uint16_t i, void *ctx, const char **right)
{
    static char r[16];
    (void)ctx;
    snprintf(r, sizeof r, "%s %d", scan_nets[i].secure ? "WPA" : "open",
             scan_nets[i].rssi);
    *right = r;
    return scan_nets[i].ssid;
}

static bool run_scan(char *err, uint16_t cap)
{
    link_reply_t r;
    uint8_t start = 1;

    scan_count = 0;
    ui_busy("Scanning for networks...");

    if (link_request(CC_NET_SCAN, &start, 1, &r) != LINK_OK) {
        snprintf(err, cap, "Scan request failed.");
        return false;
    }

    clock_t t0 = clock();
    for (;;) {
        pr_t pr;
        pr_init(&pr, r.data, r.len);
        uint8_t state = pr_u8(&pr);
        if (state == CC_SCAN_FAILED) {
            snprintf(err, cap, "Scan failed on the ESP32.");
            return false;
        }
        if (state == CC_SCAN_DONE) {
            uint8_t n = pr_u8(&pr);
            for (uint8_t i = 0; i < n && scan_count < 16; i++) {
                net_t *s = &scan_nets[scan_count];
                s->rssi = pr_i8(&pr);
                s->secure = pr_u8(&pr);
                pr_lstr(&pr, s->ssid, sizeof s->ssid);
                if (pr.err)
                    break;
                if (s->ssid[0])
                    scan_count++;
            }
            return true;
        }
        if (TICKS_SINCE(t0) > MS_TO_TICKS(15000)) {
            snprintf(err, cap, "Scan timed out.");
            return false;
        }
        delay(400);
        start = 0;
        if (link_request(CC_NET_SCAN, &start, 1, &r) != LINK_OK) {
            snprintf(err, cap, "Lost the ESP32 during scan.");
            return false;
        }
    }
}

static void connect_to(const net_t *n)
{
    char pass[CC_MAX_WIFI_PASS + 1] = "";
    char label[64];

    if (n->secure) {
        snprintf(label, sizeof label, "Password for %s:", n->ssid);
        if (!ui_prompt_text("Wi-Fi Password", label, pass, sizeof pass, true))
            return;
    }

    uint8_t pl[CC_MAX_SSID + CC_MAX_WIFI_PASS + 4];
    pw_t w;
    pw_init(&w, pl, sizeof pl);
    pw_lstr(&w, n->ssid);
    pw_lstr(&w, pass);
    memset(pass, 0, sizeof pass);

    link_reply_t r;
    link_status_t st = link_request(CC_NET_CONNECT, pl, w.len, &r);
    memset(pl, 0, sizeof pl);
    if (st != LINK_OK)
        ui_message("Connect failed", link_error_text(st, &r));
}

static void scan_screen(void)
{
    char err[48] = "";
    uint16_t sel = 0, top = 0;
    bool rescan = true;

    for (;;) {
        if (rescan) {
            err[0] = '\0';
            run_scan(err, sizeof err);
            sel = top = 0;
            rescan = false;
        }

        ui_begin_frame();
        ui_header("Available Networks");
        if (err[0])
            ui_wrap(UI_MARGIN, UI_BODY_Y + 20, UI_COLS, 3, err, C_ERROR);
        else if (!scan_count)
            ui_text_center(UI_BODY_Y + 40, "No networks found.", C_MUTED);
        else
            ui_list(UI_BODY_Y + 4, 8, scan_count, sel, &top, scan_label, NULL);
        ui_text(UI_MARGIN, UI_FOOTER_Y - 14,
                "Only 2.4 GHz networks are listed.", C_MUTED);
        ui_softkeys("Back", "", "", "Rescan", "Join");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        if (k == sk_Yequ || k == sk_Clear)
            return;
        if (k == sk_Up && sel)
            sel--;
        if (k == sk_Down && sel + 1 < scan_count)
            sel++;
        if (k == sk_Trace)
            rescan = true;
        if ((k == sk_Enter || k == sk_Graph) && scan_count) {
            connect_to(&scan_nets[sel]);
            return;
        }
    }
}

static void phone_setup_screen(void)
{
    link_reply_t r;
    uint8_t action = 1;
    char ssid[CC_MAX_SSID + 1], pass[CC_MAX_WIFI_PASS + 1], url[40];

    ui_busy("Starting setup hotspot...");
    if (link_request(CC_NET_PROVISION, &action, 1, &r) != LINK_OK) {
        ui_message("Setup failed", "The ESP32 did not start its hotspot.");
        return;
    }
    pr_t pr;
    pr_init(&pr, r.data, r.len);
    (void)pr_u8(&pr);
    pr_str(&pr, ssid, sizeof ssid);
    pr_str(&pr, pass, sizeof pass);
    pr_str(&pr, url, sizeof url);

    clock_t last = 0;
    bool done = false;

    for (;;) {
        if (!done && TICKS_SINCE(last) > MS_TO_TICKS(1000)) {
            last = clock();
            if (fetch_status() && st_state == CC_WIFI_CONNECTED)
                done = true;
        }

        ui_begin_frame();
        ui_header("Set Up With Phone");
        int y = UI_BODY_Y + 6;
        ui_text(UI_MARGIN, y, "1. On your phone, join this Wi-Fi:", C_MUTED);
        ui_text(UI_MARGIN + 16, y + 14, ssid, C_ACCENT);
        ui_text(UI_MARGIN + 16, y + 26, "Password:", C_MUTED);
        ui_text(UI_MARGIN + 96, y + 26, pass, C_TEXT);
        ui_text(UI_MARGIN, y + 46, "2. Open this address in a browser:", C_MUTED);
        ui_text(UI_MARGIN + 16, y + 60, url, C_ACCENT);
        ui_text(UI_MARGIN, y + 80, "3. Pick your network, enter its", C_MUTED);
        ui_text(UI_MARGIN + 24, y + 92, "password, and save.", C_MUTED);

        if (done) {
            char m[48];
            snprintf(m, sizeof m, "Connected to %s", st_ssid);
            ui_text_center(y + 124, m, C_ACCENT);
        } else {
            ui_text_center(y + 124, "Waiting for setup...", C_WARN);
        }
        ui_softkeys(done ? "Done" : "Cancel", "", "", "", done ? "Done" : "");
        ui_end_frame();

        uint8_t k = ui_poll_key();
        if (k == sk_Yequ || k == sk_Clear || ((k == sk_Graph || k == sk_Enter) && done)) {
            if (!done) {
                action = 0;
                link_request(CC_NET_PROVISION, &action, 1, &r);
            }
            return;
        }
    }
}

void scr_networks(void)
{
    uint16_t sel = 0, top = 0;
    bool reload = true;
    bool ok = false;
    clock_t last_status = 0;

    for (;;) {
        if (reload) {
            ui_busy("Reading network status...");
            ok = app_ensure_link() && fetch_status() && fetch_saved();
            reload = false;
            last_status = clock();
            if (sel >= saved_count)
                sel = saved_count ? saved_count - 1 : 0;
        }

        /* Follow a connection attempt live. */
        if (ok && st_state == CC_WIFI_CONNECTING &&
            TICKS_SINCE(last_status) > MS_TO_TICKS(1000)) {
            last_status = clock();
            fetch_status();
        }

        ui_begin_frame();
        ui_header("Networks");
        int y = UI_BODY_Y + 6;

        if (!ok) {
            ui_wrap(UI_MARGIN, y + 14, UI_COLS, 3,
                    "Could not reach the ESP32. Check the link in Settings.",
                    C_ERROR);
        } else {
            char line[48];
            ui_wifi_icon(UI_MARGIN, y, st_state, g_rssi);
            snprintf(line, sizeof line, "%s%s%s", app_wifi_state_text(st_state),
                     st_ssid[0] ? ": " : "", st_ssid);
            ui_text(UI_MARGIN + 22, y + 3, line,
                    st_state == CC_WIFI_CONNECTED ? C_TEXT :
                    st_state == CC_WIFI_FAILED ? C_ERROR : C_WARN);
            if (st_state == CC_WIFI_CONNECTED) {
                snprintf(line, sizeof line, "%d dBm   IP %s", g_rssi, st_ip);
                ui_text(UI_MARGIN + 22, y + 15, line, C_MUTED);
            }

            ui_text(UI_MARGIN, y + 34, "SAVED NETWORKS", C_MUTED);
            if (!saved_count)
                ui_text(UI_MARGIN, y + 50, "None yet. Scan or set up with phone.",
                        C_MUTED);
            else
                ui_list(y + 46, 6, saved_count, sel, &top, saved_label, NULL);
        }
        ui_softkeys("Back", "Scan", "Phone", "Forget", "Reload");
        ui_end_frame();

        uint8_t k = ui_poll_key();
        switch (k) {
        case 0:
            break;
        case sk_Yequ:
        case sk_Clear:
            return;
        case sk_Up:
            if (sel)
                sel--;
            break;
        case sk_Down:
            if (sel + 1 < saved_count)
                sel++;
            break;
        case sk_Graph:
            reload = true;
            break;
        case sk_Window:
            if (ok)
                scan_screen();
            reload = true;
            break;
        case sk_Zoom:
            if (ok)
                phone_setup_screen();
            reload = true;
            break;
        case sk_Trace:
        case sk_Del: {
            if (!ok || !saved_count)
                break;
            char q[64];
            snprintf(q, sizeof q, "Forget %s?", saved_nets[sel].ssid);
            if (!ui_confirm("Forget Network", q))
                break;
            link_reply_t r;
            link_status_t st = link_request(CC_NET_FORGET,
                                            &saved_nets[sel].index, 1, &r);
            if (st != LINK_OK)
                ui_message("Forget failed", link_error_text(st, &r));
            reload = true;
            break;
        }
        default:
            break;
        }
    }
}
