/* CalcChat SE screens. Same menus and flow as the CE app, drawn for a
 * 96x64 monochrome screen (24 columns x 10 rows). */
#include <string.h>
#include <payload.h>
#include "config.h"
#include "link.h"
#include "os.h"
#include "screens.h"
#include "ui.h"
#include "wrap.h"

/* The typed prompt / Wi-Fi password lives in textShadow (128 B); main()
 * blanks it before exit so the home screen comes back clean. */
#define prompt  PROMPT_RAM
static uint8_t req[PROMPT_MAX + 4];

static void fail(const char *title, link_status_t st, const link_reply_t *r)
{
    ui_message(title, link_error_text(st, r));
}

static bool need_link(void)
{
    if (g_link.up || link_hello() == LINK_OK)
        return true;
    ui_message("ESP32", "No answer. Check the cable.");
    return false;
}

/* ---- splash ----------------------------------------------------------- */

static void splash(uint8_t pct, const char *status, bool keys)
{
    lcd_clear();
    lcd_text2(16, 6, "CalcChat");
    lcd_invert(16 + 32, 5, 32, 12);          /* "Chat" in reverse, like the accent */
    lcd_center(21, APP_TAGLINE);
    lcd_rect(15, 30, 66, 6);
    lcd_fill(16, 31, (uint8_t)(64u * pct / 100), 4, true);
    lcd_center(38, "by Arxhsz");
    lcd_center(45, status);
    if (keys) {
        lcd_center(51, "v" APP_VERSION);
        ui_softkeys("Exit", "", "", "", "Try");
    } else {
        lcd_center(57, "v" APP_VERSION);
    }
    lcd_show();
}

bool scr_startup(void)
{
    for (;;) {
        splash(15, "Starting...", false);
        delay_ms(150);
        splash(40, "Connecting to ESP32...", false);
        link_status_t st = link_hello();
        if (st == LINK_OK) {
            splash(100, g_link.wifi == CC_WIFI_CONNECTED ? "Wi-Fi connected" : "ESP32 ready", false);
            delay_ms(500);
            return true;
        }
        splash(65, "ESP32 not responding", true);
        for (;;) {
            uint8_t k = ui_key();
            if (k == K_YEQU || k == K_CLEAR)
                return false;
            if (k == K_GRAPH || k == K_ENTER)
                break;
        }
    }
}

/* ---- chat ------------------------------------------------------------- */

#define TR      TEXT_RAM
static uint16_t tr_len;

/* Keep the newest text: drop whole lines from the front when full. */
static void tr_add(const char *s, uint16_t n)
{
    if (n > TEXT_RAM_SIZE - 1)
        s += n - (TEXT_RAM_SIZE - 1), n = TEXT_RAM_SIZE - 1;
    if (tr_len + n >= TEXT_RAM_SIZE) {
        uint16_t drop = tr_len + n - (TEXT_RAM_SIZE - 1);
        while (drop < tr_len && TR[drop - 1] != '\n')
            drop++;
        memmove(TR, TR + drop, tr_len - drop);
        tr_len -= drop;
    }
    for (uint16_t i = 0; i < n; i++) {
        char c = s[i];
        TR[tr_len++] = (c == '\n' || (c >= 32 && c < 127)) ? c : '?';
    }
    TR[tr_len] = '\0';
}

static uint8_t count_lines(void)
{
    uint16_t n = tr_len, adv, off = 0;
    uint8_t lines = 0;
    while (n) {
        wrap_next(TR + off, n, COLS, &adv);
        off += adv;
        n -= adv;
        lines++;
    }
    return lines;
}

static void draw_chat(const char *title, uint8_t scroll, const char *status)
{
    ui_header(title);
    uint8_t total = count_lines();
    uint8_t rows = 7;
    uint8_t first = total > rows + scroll ? total - rows - scroll : 0;
    uint16_t n = tr_len, adv, off = 0;
    uint8_t line = 0, y = BODY_Y;
    while (n && y < BODY_Y + rows * CH_H) {
        uint16_t len = wrap_next(TR + off, n, COLS, &adv);
        if (line >= first) {
            lcd_textn(0, y, TR + off, (uint8_t)len);
            y += CH_H;
        }
        off += adv;
        n -= adv;
        line++;
    }
    if (!tr_len) {
        lcd_center(BODY_Y + 12, "Ask anything.");
        lcd_center(BODY_Y + 24, "[enter] to type");
    }
    if (status)
        lcd_textn(0, BODY_Y + rows * CH_H, status, COLS);
}

/* Read the tail of a stored chat into TR. Transcript bytes: 0x01 user,
 * 0x02 assistant, then text. */
static void load_chat(uint16_t id)
{
    link_reply_t r;
    pw_t w;
    uint16_t off = 0, total = 0;
    bool first = true;
    tr_len = 0;
    TR[0] = '\0';
    for (;;) {
        pw_init(&w, req, sizeof req);
        pw_u16(&w, id);
        pw_u16(&w, off);
        if (link_request(CC_CHAT_READ, req, w.len, &r) != LINK_OK || r.len < 4)
            return;
        total = (uint16_t)(r.data[0] | r.data[1] << 8);
        if (first && total > TEXT_RAM_SIZE - 40) {
            off = total - (TEXT_RAM_SIZE - 40);   /* only the tail fits */
            first = false;
            continue;
        }
        first = false;
        uint16_t n = r.len - 4;
        const uint8_t *d = r.data + 4;
        for (uint16_t i = 0; i < n; i++) {
            if (d[i] == CC_ROLE_USER) tr_add("\n> ", 3);
            else if (d[i] == CC_ROLE_ASSISTANT) tr_add("\n", 1);
            else tr_add((const char *)d + i, 1);
        }
        off += n;
        if (!n || off >= total)
            break;
    }
}

static void ask(uint16_t *chat_id, const char *title)
{
    link_reply_t r;
    pw_t w;
    link_status_t st;

    pw_init(&w, req, sizeof req);
    pw_u16(&w, *chat_id);
    pw_text(&w, prompt);
    tr_add(tr_len ? "\n> " : "> ", tr_len ? 3 : 2);
    tr_add(prompt, (uint16_t)strlen(prompt));
    tr_add("\n", 1);
    draw_chat(title, 0, "thinking...");
    lcd_show();

    st = link_request(CC_PROMPT, req, w.len, &r);
    if (st != LINK_OK) {
        tr_add("[", 1);
        const char *e = link_error_text(st, &r);
        tr_add(e, (uint16_t)strlen(e));
        tr_add("]\n", 2);
        return;
    }
    *chat_id = (uint16_t)(r.data[0] | r.data[1] << 8);

    uint16_t off = 0;
    for (;;) {
        uint8_t k = ui_poll();
        if (k == K_CLEAR || k == K_TRACE) {
            link_request(CC_CANCEL, 0, 0, &r);
            tr_add(" [stopped]", 10);
            return;
        }
        pw_init(&w, req, sizeof req);
        pw_u16(&w, off);
        st = link_request(CC_STREAM, req, w.len, &r);
        if (st != LINK_OK) {
            tr_add(" [link lost]", 12);
            return;
        }
        uint8_t flags = r.data[0];
        uint16_t at = (uint16_t)(r.data[1] | r.data[2] << 8);
        uint16_t n = r.len - 3;
        if (at == off && n) {
            if (flags & CC_STREAM_ERROR) tr_add("[", 1);
            tr_add((const char *)r.data + 3, n);
            if (flags & CC_STREAM_ERROR) tr_add("]", 1);
            off += n;
            draw_chat(title, 0, "[clear] stop");
            lcd_show();
        }
        if ((flags & (CC_STREAM_DONE | CC_STREAM_IDLE)) && n < CC_CHUNK_SIZE)
            return;
        if (n < CC_CHUNK_SIZE)
            delay_ms(CC_POLL_MS);
    }
}

void scr_chat(uint16_t chat_id, const char *title)
{
    uint8_t scroll = 0;
    char head[20];
    strncpy(head, title && title[0] ? title : "New Chat", sizeof head - 1);
    head[sizeof head - 1] = '\0';

    tr_len = 0;
    TR[0] = '\0';
    if (chat_id) {
        ui_busy("Loading chat...");
        load_chat(chat_id);
    }
    for (;;) {
        draw_chat(head, scroll, 0);
        ui_softkeys("Back", "New", "", "", "Type");
        lcd_show();
        uint8_t k = ui_key();
        if (k == K_YEQU || k == K_CLEAR)
            return;
        if (k == K_UP) scroll++;
        else if (k == K_DOWN && scroll) scroll--;
        else if (k == K_WINDOW) {
            chat_id = 0;
            tr_len = 0;
            TR[0] = '\0';
            strcpy(head, "New Chat");
        } else if (k == K_ENTER || k == K_GRAPH) {
            prompt[0] = '\0';
            if (!ui_input(head, "Message:", prompt, PROMPT_MAX + 1, false) || !prompt[0])
                continue;
            if (!need_link())
                continue;
            scroll = 0;
            ask(&chat_id, head);
        }
    }
}

/* ---- history ---------------------------------------------------------- */

void scr_history(void)
{
    /* Titles go in TEXT_RAM while browsing (the chat buffer is free). */
    static uint16_t ids[CC_CHAT_PAGE_SIZE];
    const char *labels[CC_CHAT_PAGE_SIZE];
    link_reply_t r;
    uint8_t page = 0, sel = 0;

    if (!need_link())
        return;
    for (;;) {
        ui_busy("Loading chats...");
        if (link_request(CC_CHAT_LIST, &page, 1, &r) != LINK_OK || r.len < 3) {
            ui_message("Chats", "Can't read chats.");
            return;
        }
        uint8_t total = r.data[0], count = r.data[2];
        if (!total) {
            ui_message("Chat History", "No saved chats yet.");
            return;
        }
        pr_t p;
        pr_init(&p, r.data + 3, r.len - 3);
        char *t = TEXT_RAM;
        for (uint8_t i = 0; i < count; i++) {
            ids[i] = pr_u16(&p);
            pr_lstr(&p, t, 24);
            labels[i] = t;
            t += 25;
        }
        int pick = ui_menu(page ? "Chat History (more)" : "Chat History", labels, count, sel);
        if (pick < 0) {
            if (!page)
                return;
            page = 0;
            continue;
        }
        if (pick == count - 1 && (uint16_t)(page + 1) * CC_CHAT_PAGE_SIZE < total &&
            ui_confirm("More chats", "Next page? (No = open chat)")) {
            page++;
            sel = 0;
            continue;
        }
        char title[20];
        strncpy(title, labels[pick], sizeof title - 1);
        title[sizeof title - 1] = '\0';
        scr_chat(ids[pick], title);
        sel = (uint8_t)pick;
    }
}

/* ---- networks ------------------------------------------------------- */

static void net_status_line(char *out)
{
    link_reply_t r;
    char *e = out;
    if (link_request(CC_NET_STATUS, 0, 0, &r) != LINK_OK || r.len < 2) {
        strcpy(out, "Wi-Fi: ?");
        return;
    }
    g_link.wifi = r.data[0];
    static const char *const names[] = { "Off", "Not set up", "Connecting", "Connected", "Failed", "Setup" };
    e = cat(e, "Wi-Fi: ");
    e = cat(e, r.data[0] < 6 ? names[r.data[0]] : "?");
    if (r.data[0] == CC_WIFI_CONNECTED || r.data[0] == CC_WIFI_CONNECTING) {
        e = cat(e, " ");
        strncpy(e, (const char *)r.data + 2, 40);
        e[40] = '\0';
    }
}

static void scan_and_join(void)
{
    link_reply_t r;
    uint8_t start = 1;
    const char *labels[10];
    static uint8_t secure[10];

    ui_busy("Scanning (2.4 GHz)...");
    if (link_request(CC_NET_SCAN, &start, 1, &r) != LINK_OK) {
        ui_message("Scan", "No answer.");
        return;
    }
    start = 0;
    for (uint8_t i = 0; i < 40 && r.data[0] == CC_SCAN_RUNNING; i++) {
        delay_ms(300);
        if (link_request(CC_NET_SCAN, &start, 1, &r) != LINK_OK)
            break;
    }
    if (r.data[0] != CC_SCAN_DONE || !r.data[1]) {
        ui_message("Scan", "No networks found.");
        return;
    }
    uint8_t n = r.data[1] > 10 ? 10 : r.data[1];
    pr_t p;
    pr_init(&p, r.data + 2, r.len - 2);
    char *t = TEXT_RAM;
    for (uint8_t i = 0; i < n; i++) {
        (void)pr_i8(&p);
        secure[i] = pr_u8(&p);
        pr_lstr(&p, t, CC_MAX_SSID + 1);
        labels[i] = t;
        t += CC_MAX_SSID + 2;
    }
    int pick = ui_menu("Pick a network", labels, n, 0);
    if (pick < 0)
        return;
    prompt[0] = '\0';
    if (secure[pick] && !ui_input("Wi-Fi password", labels[pick], prompt, CC_MAX_WIFI_PASS + 1, true))
        return;
    pw_t w;
    pw_init(&w, req, sizeof req);
    pw_lstr(&w, labels[pick]);
    pw_lstr(&w, prompt);
    link_status_t st = link_request(CC_NET_CONNECT, req, w.len, &r);
    memset(prompt, 0, PROMPT_MAX + 1);
    if (st != LINK_OK)
        fail("Join", st, &r);
    else
        ui_busy("Connecting...");          /* no key needed: setup shows progress */
}

static void saved_networks(void)
{
    link_reply_t r;
    const char *labels[CC_MAX_SAVED_NETS];
    static uint8_t index[CC_MAX_SAVED_NETS];

    if (link_request(CC_NET_SAVED, 0, 0, &r) != LINK_OK || !r.len || !r.data[0]) {
        ui_message("Saved networks", "None saved yet.");
        return;
    }
    uint8_t n = r.data[0] > CC_MAX_SAVED_NETS ? CC_MAX_SAVED_NETS : r.data[0];
    pr_t p;
    pr_init(&p, r.data + 1, r.len - 1);
    char *t = TEXT_RAM;
    for (uint8_t i = 0; i < n; i++) {
        index[i] = pr_u8(&p);
        (void)pr_u8(&p);
        pr_lstr(&p, t, CC_MAX_SSID + 1);
        labels[i] = t;
        t += CC_MAX_SSID + 2;
    }
    int pick = ui_menu("Saved (enter=forget)", labels, n, 0);
    if (pick >= 0 && ui_confirm("Forget network", labels[pick])) {
        link_status_t st = link_request(CC_NET_FORGET, &index[pick], 1, &r);
        if (st != LINK_OK)
            fail("Forget", st, &r);
    }
}

void scr_networks(void)
{
    static const char *const items[] = { "Scan and join", "Saved networks", "Refresh" };
    if (!need_link())
        return;
    for (;;) {
        char status[64];
        net_status_line(status);
        ui_header("Networks");
        ui_wrap(BODY_Y, 2, status);
        for (uint8_t i = 0; i < 3; i++) {
            char line[26];
            char *e = u8s(line, i + 1);
            e = cat(e, " ");
            cat(e, items[i]);
            lcd_text(2, BODY_Y + 16 + i * CH_H, line);
        }
        ui_softkeys("Back", "Scan", "", "List", "");
        lcd_show();
        uint8_t k = ui_key();
        if (k == K_YEQU || k == K_CLEAR) return;
        if (k == K_1 || k == K_WINDOW) scan_and_join();
        else if (k == K_2 || k == K_TRACE) saved_networks();
    }
}

/* ---- pairing / update / reset ---------------------------------------- */

/* First-run setup: welcome -> Wi-Fi -> name. The ESP32 registers itself
 * with the gateway using its built-in enrollment key; only an ESP32 without
 * the key asks for the owner's 8-digit setup PIN. */
static bool registered(void)
{
    link_reply_t r;
    uint8_t act = CC_PAIR_ACT_STATUS;
    return link_request(CC_PAIR, &act, 1, &r) == LINK_OK && r.len && r.data[0] == CC_PAIR_PAIRED;
}

bool scr_setup(bool first_run)
{
    link_reply_t r;
    pw_t w;
    char name[CC_MAX_TITLE + 1];
    /* PAIR status flags (last byte): server key, removed, blocked. */
    uint8_t a0 = CC_PAIR_ACT_STATUS, fl = 0;
    if (link_request(CC_PAIR, &a0, 1, &r) == LINK_OK && r.len)
        fl = r.data[r.len - 1];

    if (first_run) {
        ui_header((fl & CC_PAIR_FLAG_REMOVED) ? "Removed" : "Welcome");
        lcd_text2(16, BODY_Y + 2, "CalcChat");
        lcd_center(BODY_Y + 20, (fl & CC_PAIR_FLAG_REMOVED) ? "The owner removed it." : "Let's set you up:");
        lcd_center(BODY_Y + 28, (fl & CC_PAIR_FLAG_REMOVED) ? "Rejoin with a name." : "Wi-Fi and a name.");
        ui_softkeys("Back", "", "", "", "Go");
        lcd_show();
        uint8_t k = ui_key();
        if (k != K_ENTER && k != K_GRAPH)
            return false;
    }
    /* 1: Wi-Fi */
    while (g_link.wifi != CC_WIFI_CONNECTED) {
        scan_and_join();
        for (uint8_t i = 0; i < 20 && g_link.wifi != CC_WIFI_CONNECTED &&
                            (i < 2 || g_link.wifi != CC_WIFI_FAILED); i++) {
            ui_busy("Connecting...");
            delay_ms(1000);
            net_status_line(TEXT_RAM);
        }
        if (g_link.wifi != CC_WIFI_CONNECTED &&
            !ui_confirm("Wi-Fi", "Not connected. Try again?"))
            return false;
    }
    /* 2: name, then register: the built-in key (empty PIN), else the PIN.
     * After a failure (e.g. name taken) it asks for the name again. */
    strcpy(name, "My SE");
    for (;;) {
        if (!ui_input("Setup 2/2", "Name this calculator:", name, sizeof name, false) || !name[0])
            return false;
        prompt[0] = '\0';
        if (!(fl & CC_PAIR_FLAG_KEY) &&
            !ui_input("Setup PIN", "8-digit setup PIN:", prompt, CC_SETUP_PIN_LEN + 1, false))
            return false;
        pw_init(&w, req, sizeof req);
        pw_u8(&w, CC_PAIR_ACT_REGISTER);
        pw_lstr(&w, name);
        pw_lstr(&w, prompt);
        ui_busy("Setting up...");
        link_status_t st = link_request(CC_PAIR, req, w.len, &r);
        memset(prompt, 0, CC_SETUP_PIN_LEN + 1);
        if (st != LINK_OK) {
            fail("Setup", st, &r);
            continue;
        }
        uint8_t state = CC_PAIR_REQUEST;
        for (uint8_t i = 0; i < 40 && state == CC_PAIR_REQUEST; i++) {
            delay_ms(500);
            if (link_request(CC_PAIR, &a0, 1, &r) == LINK_OK && r.len)
                state = r.data[0];
        }
        if (state == CC_PAIR_PAIRED)
            break;
        /* Message is the 3rd string after the state byte. */
        pr_t p;
        pr_init(&p, r.data + 1, r.len - 1);
        pr_str(&p, TEXT_RAM, 2);
        pr_str(&p, TEXT_RAM, 2);
        pr_str(&p, TEXT_RAM, 64);
        ui_message("Setup", TEXT_RAM[0] ? TEXT_RAM : "Setup failed.");
        if (r.data[r.len - 1] & CC_PAIR_FLAG_BLOCKED)
            return false;
    }
    ui_message("All set", "You're ready! Pick New Chat.");
    return true;
}

bool scr_needs_setup(void)
{
    return g_link.up && !registered();
}

void scr_update(bool now)
{
    link_reply_t r;
    uint8_t act = CC_FW_ACT_CHECK;
    if (!need_link())
        return;
    /* "Install now" from the update box starts right away; a ready
     * download is shown with Install; otherwise check. */
    if (g_link.flags & CC_FLAG_UPDATE)
        act = now ? CC_FW_ACT_INSTALL : CC_FW_ACT_STATUS;
    ui_busy("Checking for updates...");
    link_status_t st = link_request(CC_FW_STATUS, &act, 1, &r);
    for (;;) {
        if (st != LINK_OK) {
            fail("ESP32 update", st, &r);
            return;
        }
        pr_t p;
        pr_init(&p, r.data, r.len);
        uint8_t state = pr_u8(&p), pct = pr_u8(&p);
        char cur[12], avail[12], msg[48];
        pr_str(&p, cur, sizeof cur);
        pr_str(&p, avail, sizeof avail);
        pr_str(&p, msg, sizeof msg);

        ui_header("ESP32 Update");
        char line[26], *e;
        e = cat(line, "Installed: ");
        cat(e, cur);
        lcd_text(0, BODY_Y, line);
        e = cat(line, "Latest:    ");
        cat(e, avail[0] ? avail : "-");
        lcd_text(0, BODY_Y + 6, line);
        ui_wrap(BODY_Y + 14, 3, msg);
        bool busy = state == CC_FW_CHECKING || state == CC_FW_DOWNLOADING;
        bool can = state == CC_FW_AVAILABLE || state == CC_FW_STAGED;
        if (state == CC_FW_DOWNLOADING) {
            lcd_rect(15, BODY_Y + 34, 66, 6);
            lcd_fill(16, BODY_Y + 35, (uint8_t)(64u * pct / 100), 4, true);
        }
        ui_softkeys(busy ? "" : "Back", "", "", busy ? "" : "Chk", can ? "Inst" : "");
        lcd_show();

        if (state == CC_FW_READY) {
            ui_busy("Restarting ESP32...");
            g_link.up = false;
            for (uint8_t i = 0; i < 10 && link_hello() != LINK_OK; i++)
                delay_ms(1000);
            ui_message("ESP32 update", g_link.up ? "Updated." :
                       "ESP32 not back yet.");
            return;
        }
        if (busy) {
            delay_ms(700);
            act = CC_FW_ACT_STATUS;
        } else {
            uint8_t k = ui_key();
            if (k == K_YEQU || k == K_CLEAR)
                return;
            if (k == K_TRACE)
                act = CC_FW_ACT_CHECK;
            else if ((k == K_GRAPH || k == K_ENTER) && can &&
                     ui_confirm("Install update", "The ESP32 restarts; chat pauses."))
                act = CC_FW_ACT_INSTALL;
            else
                continue;
        }
        st = link_request(CC_FW_STATUS, &act, 1, &r);
    }
}

bool scr_factory_reset(void)
{
    link_reply_t r;
    if (!ui_confirm("Factory reset", "Erase Wi-Fi, setup and chats? No undo."))
        return false;
    if (!need_link())
        return false;
    ui_busy("Erasing...");
    link_status_t st = link_request(CC_FACTORY_RESET, (const uint8_t *)"ERASE", 5, &r);
    if (st != LINK_OK) {
        fail("Factory reset", st, &r);
        return false;
    }
    g_link.up = false;
    ui_message("Factory reset", "Erased. CalcChat will close.");
    return true;
}

/* ---- settings / info ------------------------------------------------- */

static void setting_text(uint8_t key, const char *value, char *out, uint8_t cap)
{
    link_reply_t r;
    pw_t w;
    pw_init(&w, req, sizeof req);
    pw_u8(&w, key);
    if (value)
        pw_text(&w, value);
    out[0] = '\0';
    if (link_request(value ? CC_SETTING_SET : CC_SETTING_GET, req, w.len, &r) != LINK_OK || r.len < 1)
        return;
    uint16_t n = r.len - 1;
    if (n >= cap) n = cap - 1;
    memcpy(out, r.data + 1, n);
    out[n] = '\0';
}

static void next_model(void)
{
    char cur[24];
    char *opts = TEXT_RAM;
    setting_text(CC_SET_MODEL, 0, cur, sizeof cur);
    setting_text(CC_SET_MODEL_OPTIONS, 0, opts, 200);
    if (!opts[0]) {
        ui_message("AI model", "No model list.");
        return;
    }
    /* Pick the option after the current one. */
    char *p = opts, *first = opts, *next = 0;
    bool take = false;
    while (*p) {
        char *end = p;
        while (*end && *end != '\n') end++;
        char saved = *end;
        *end = '\0';
        if (take && !next) next = p;
        if (!strcmp(p, cur)) take = true;
        if (!saved) break;
        p = end + 1;
    }
    p = next ? next : first;
    char pick[24];
    strncpy(pick, p, sizeof pick - 1);
    pick[sizeof pick - 1] = '\0';
    setting_text(CC_SET_MODEL, pick, cur, sizeof cur);
    ui_message("AI model", cur);
}

void scr_settings(void)
{
    static const char *const items[] = {
        "Set up again", "ESP32 update", "AI model (next)", "Factory reset",
    };
    uint8_t sel = 0;
    for (;;) {
        int pick = ui_menu("Settings", items, 4, sel);
        if (pick < 0)
            return;
        sel = (uint8_t)pick;
        if (!need_link())
            continue;
        switch (pick) {
        case 0: scr_setup(false); break;
        case 1: scr_update(false); break;
        case 2: next_model(); break;
        case 3:
            if (scr_factory_reset())
                g_quit = true;
            break;
        }
        if (g_quit)
            return;
    }
}

void scr_info(void)
{
    link_reply_t r;
    uint8_t top = 0;
    if (!need_link())
        return;
    ui_busy("Reading...");
    if (link_request(CC_SYSINFO, 0, 0, &r) != LINK_OK) {
        ui_message("System Info", "No answer.");
        return;
    }
    /* "key\tvalue\n" lines -> "key: value" in TEXT_RAM. */
    char *t = TEXT_RAM;
    t = cat(t, "CalcChat SE " APP_VERSION "\n");
    for (uint16_t i = 0; i < r.len && t < TEXT_RAM + TEXT_RAM_SIZE - 3; i++) {
        char c = (char)r.data[i];
        if (c == '\t') { *t++ = ':'; *t++ = ' '; }
        else *t++ = c;
    }
    *t = '\0';
    for (;;) {
        ui_header("System Info");
        uint16_t n = (uint16_t)strlen(TEXT_RAM), adv, off = 0;
        uint8_t line = 0, y = BODY_Y;
        while (n && y < FOOT_Y - 2) {
            uint16_t len = wrap_next(TEXT_RAM + off, n, COLS, &adv);
            if (line >= top) {
                lcd_textn(0, y, TEXT_RAM + off, (uint8_t)len);
                y += CH_H;
            }
            off += adv;
            n -= adv;
            line++;
        }
        ui_softkeys("Back", "", "", "", "");
        lcd_show();
        uint8_t k = ui_key();
        if (k == K_YEQU || k == K_CLEAR) return;
        if (k == K_DOWN && n) top++;
        if (k == K_UP && top) top--;
    }
}

/* ---- main menu -------------------------------------------------------- */

void scr_menu(void)
{
    static const char *const base[] = {
        "1 New Chat", "2 Chat History", "3 Networks", "4 Settings",
        "5 System Info", "6 Exit",
    };
    static bool asked;            /* update box shown for this update */
    uint8_t sel = 0, count = 6;
    for (;;) {
        bool upd = g_link.up && (g_link.flags & CC_FLAG_UPDATE);
        if (!upd)
            asked = false;
        ui_header(APP_NAME);
        for (uint8_t i = 0; i < count; i++)
            lcd_text(2, BODY_Y + i * CH_H, base[i]);
        lcd_invert(0, BODY_Y + sel * CH_H - 1, LCD_W, CH_H);
        lcd_text(0, BODY_Y + 43, upd ? "ESP32 update ready" :
                 !g_link.up ? "ESP32 not responding" : "");
        ui_softkeys("Quit", "", "", upd ? "Updt" : "", "Open");
        lcd_show();

        /* A new update: ask in a box over the menu, once. */
        if (upd && !asked) {
            asked = true;
            dialog("Update ready", "Install it now? [del] skips it.", "No", "Yes");
            uint8_t k = ui_key();
            if (k == K_ENTER || k == K_GRAPH)
                scr_update(true);
            else if (k == K_DEL) {
                uint8_t act = CC_FW_ACT_SKIP;
                link_reply_t r;
                link_request(CC_FW_STATUS, &act, 1, &r);
                g_link.flags = 0;
            }
            continue;
        }

        /* Redraw if an update becomes ready while the menu is open. */
        uint8_t k = 0, n = 0;
        while (!(k = os_getcsc())) {
            delay_ms(5);
            if (++n >= 10) {
                n = 0;
                link_tick();
                if ((g_link.up && (g_link.flags & CC_FLAG_UPDATE)) != upd)
                    break;
            }
        }
        int pick = -1;
        if (k == K_UP) sel = sel ? sel - 1 : count - 1;
        else if (k == K_DOWN) sel = (uint8_t)((sel + 1) % count);
        else if (k == K_ENTER || k == K_GRAPH) pick = sel;
        else if (k == K_CLEAR || k == K_YEQU) return;
        if (k == K_1) pick = 0;
        else if (k == K_2) pick = 1;
        else if (k == K_3) pick = 2;
        else if (k == K_4) pick = 3;
        else if (k == K_5) pick = 4;
        else if (k == K_6) pick = 5;
        else if (k == K_TRACE && upd) pick = 6;
        if (pick < 0)
            continue;
        sel = (uint8_t)pick;
        switch (pick) {
        case 0: scr_chat(0, 0); break;
        case 1: scr_history(); break;
        case 2: scr_networks(); break;
        case 3: scr_settings(); break;
        case 4: scr_info(); break;
        case 6: scr_update(true); break;
        default: return;
        }
        if (g_quit)
            return;
    }
}
