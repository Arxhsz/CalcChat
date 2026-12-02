/*
 * Demo responder: a simulated ESP32 that speaks protocol v1 on the
 * calculator itself. Requests pass through the real frame encoder and
 * parser, so demo mode exercises the same code path as the UART link.
 *
 * It is also the reference behaviour for the ESP32 firmware.
 */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "config.h"
#include "frame.h"
#include "payload.h"
#include "transport.h"

#define DEMO_CHATS       4
#define DEMO_CHAT_BYTES  1200
#define DEMO_GEN_MAX     1100
#define DEMO_REVEAL      22   /* characters revealed per STREAM poll */

typedef struct {
    bool     used;
    uint16_t id;
    char     title[CC_MAX_TITLE + 1];
    uint16_t len;
    char     tr[DEMO_CHAT_BYTES];
} demo_chat_t;

typedef struct {
    const char *ssid;
    int8_t      rssi;
    uint8_t     secure;
} demo_net_t;

static const demo_net_t scan_list[] = {
    { "HomeNet-2G",     -48, 1 },
    { "Arxhsz-Hotspot", -55, 1 },
    { "CoffeeShop",     -67, 0 },
    { "ESP_TEST",       -72, 1 },
    { "Library-Guest",  -81, 0 },
};
#define SCAN_COUNT (sizeof scan_list / sizeof scan_list[0])

static bool initialised;

static frame_parser_t in;
static uint8_t  out[CC_MAX_FRAME];
static uint16_t out_len, out_pos;
static uint8_t  last_seq, last_type;
static bool     have_last;
static uint8_t  resp[CC_MAX_PAYLOAD];

static demo_chat_t chats[DEMO_CHATS];
static uint16_t next_chat_id;

static char     gen[DEMO_GEN_MAX];
static uint16_t gen_len, gen_shown;
static bool     gen_exists, gen_active;
static int8_t   gen_chat;

static uint8_t  wifi_state;
static char     wifi_ssid[CC_MAX_SSID + 1];
static int8_t   wifi_rssi;
static uint8_t  connect_polls, scan_polls;

/* Simulated pairing / firmware update. */
static uint8_t  pair_state = CC_PAIR_NONE;
static uint8_t  pair_polls;
static uint8_t  fw_state = CC_FW_IDLE;
static uint8_t  fw_pct;
static uint8_t  ping_count;
static bool     scanning;

static char     saved[CC_MAX_SAVED_NETS][CC_MAX_SSID + 1];
static uint8_t  saved_count;

static uint8_t  model_idx;
static uint8_t  sleep_min = 5;
static bool     streaming_on = true;
static clock_t  boot_time;

static const char *const models[] = {
    "demo-fast", "demo-balanced", "demo-precise"
};

/* ---- chat storage ---------------------------------------------------- */

static void chat_append(demo_chat_t *c, const char *s, uint16_t n)
{
    if (n > DEMO_CHAT_BYTES)
        n = DEMO_CHAT_BYTES;

    /* Drop the oldest whole messages until it fits. */
    while (c->len + n > DEMO_CHAT_BYTES) {
        uint16_t i = 1;
        while (i < c->len && c->tr[i] != CC_ROLE_USER &&
               c->tr[i] != CC_ROLE_ASSISTANT)
            i++;
        memmove(c->tr, c->tr + i, c->len - i);
        c->len -= i;
    }
    memcpy(c->tr + c->len, s, n);
    c->len += n;
}

static void chat_append_msg(demo_chat_t *c, uint8_t role, const char *s)
{
    char r = (char)role;
    chat_append(c, &r, 1);
    chat_append(c, s, (uint16_t)strlen(s));
}

static demo_chat_t *chat_find(uint16_t id)
{
    for (uint8_t i = 0; i < DEMO_CHATS; i++)
        if (chats[i].used && chats[i].id == id)
            return &chats[i];
    return NULL;
}

static demo_chat_t *chat_new(const char *first_prompt)
{
    demo_chat_t *slot = NULL;

    for (uint8_t i = 0; i < DEMO_CHATS; i++)
        if (!chats[i].used) {
            slot = &chats[i];
            break;
        }
    if (!slot) {
        /* Evict the lowest id (oldest). */
        slot = &chats[0];
        for (uint8_t i = 1; i < DEMO_CHATS; i++)
            if (chats[i].id < slot->id)
                slot = &chats[i];
    }

    memset(slot, 0, sizeof *slot);
    slot->used = true;
    slot->id = next_chat_id++;

    uint8_t n = 0;
    for (const char *p = first_prompt; *p && n < 24; p++)
        slot->title[n++] = *p;
    if (first_prompt[n])
        slot->title[n++] = '~';
    slot->title[n] = '\0';
    return slot;
}

static void demo_init(void)
{
    demo_chat_t *c;

    memset(chats, 0, sizeof chats);
    next_chat_id = 1;

    c = chat_new("Welcome to CalcChat");
    chat_append_msg(c, CC_ROLE_USER, "What is CalcChat?");
    chat_append_msg(c, CC_ROLE_ASSISTANT,
        "CalcChat connects this calculator to an ESP32 inside the case. "
        "The ESP32 handles Wi-Fi and talks to an AI service; the "
        "calculator handles the keyboard and screen.\n\n"
        "You are in demo mode, so these replies come from a simulator "
        "running on the calculator.");

    c = chat_new("Quadratic formula");
    chat_append_msg(c, CC_ROLE_USER, "quadratic formula?");
    chat_append_msg(c, CC_ROLE_ASSISTANT,
        "For ax^2+bx+c=0:\n  x = (-b +/- sqrt(b^2-4ac)) / (2a)\n"
        "The discriminant b^2-4ac tells you the number of real roots: "
        ">0 two, =0 one, <0 none.");

    wifi_state = CC_WIFI_CONNECTED;
    strcpy(wifi_ssid, "HomeNet-2G");
    wifi_rssi = -48;
    strcpy(saved[0], "HomeNet-2G");
    saved_count = 1;

    gen_exists = gen_active = false;
    boot_time = clock();
    initialised = true;
}

/* ---- fake generation ------------------------------------------------- */

static bool contains_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] &&
               tolower((unsigned char)hay[i]) == needle[i])
            i++;
        if (i == n)
            return true;
    }
    return false;
}

static void compose_reply(const char *prompt)
{
    if (contains_ci(prompt, "hello") || contains_ci(prompt, "hi ")) {
        snprintf(gen, sizeof gen,
            "Hello! This is CalcChat in demo mode. Ask me anything and "
            "I will answer with canned text so you can try the interface.");
    } else if (contains_ci(prompt, "deriv")) {
        snprintf(gen, sizeof gen,
            "The derivative measures how fast a function changes.\n\n"
            "Power rule: d/dx x^n = n*x^(n-1)\n"
            "Product rule: (fg)' = f'g + fg'\n"
            "Chain rule: f(g(x))' = f'(g(x))*g'(x)\n\n"
            "Example: d/dx 3x^2 = 6x.");
    } else if (contains_ci(prompt, "long") || contains_ci(prompt, "test")) {
        snprintf(gen, sizeof gen,
            "This is a long reply for testing scrolling and word wrap.\n\n"
            "1. Replies stream in 128-byte chunks. The calculator asks for "
            "the next chunk about every 150 ms, so nothing is lost while "
            "the screen redraws.\n\n"
            "2. Use the up and down arrows to scroll. When you scroll up "
            "the view stops following new text; scroll back to the bottom "
            "to follow again.\n\n"
            "3. Very long words like Pneumonoultramicroscopicsilicovolcano"
            "coniosis are broken at the screen edge.\n\n"
            "4. Press [trace] to stop a reply part way through.\n\n"
            "5. Chats are stored on the ESP32, not in calculator RAM.");
    } else {
        snprintf(gen, sizeof gen,
            "(Demo reply) You wrote %u characters:\n\"%.200s\"\n\n"
            "Real answers need the ESP32 firmware. Try asking about "
            "derivatives, or type \"long\" to test scrolling.",
            (unsigned)strlen(prompt), prompt);
    }
    gen_len = (uint16_t)strlen(gen);
    gen_shown = 0;
    gen_exists = gen_active = true;
}

static void finish_generation(bool cancelled)
{
    if (!gen_active)
        return;
    gen_active = false;

    demo_chat_t *c = gen_chat >= 0 ? &chats[gen_chat] : NULL;
    if (!c || !c->used)
        return;

    char r = (char)CC_ROLE_ASSISTANT;
    chat_append(c, &r, 1);
    chat_append(c, gen, gen_shown);
    if (cancelled)
        chat_append(c, " [stopped]", 10);
}

/* ---- request handlers ------------------------------------------------ */

static uint16_t err(pw_t *w, uint8_t code, const char *msg, uint8_t *type)
{
    *type = CC_ERROR;
    w->len = 0;
    pw_u8(w, code);
    pw_text(w, msg);
    return w->len;
}

static void handle(uint8_t type, const uint8_t *pl, uint16_t len,
                   uint8_t *rtype, pw_t *w)
{
    pr_t r;
    pr_init(&r, pl, len);
    *rtype = CC_RESPONSE(type);

    switch (type) {
    case CC_HELLO:
        pw_u8(w, CC_PROTO_VERSION);
        pw_u8(w, 0); pw_u8(w, 1); pw_u8(w, 0);
        pw_u16(w, CC_CAP_WIFI | CC_CAP_CHAT_STORE | CC_CAP_STREAMING |
                  CC_CAP_PAIRING | CC_CAP_OTA | CC_CAP_FACTORY_RESET |
                  CC_CAP_DEMO);
        pw_u8(w, wifi_state);
        pw_u8(w, fw_state == CC_FW_STAGED ? CC_FLAG_UPDATE : 0);
        break;

    case CC_PING:
        pw_u8(w, wifi_state);
        pw_u8(w, gen_active ? 1 : 0);
        /* Pretend an update was found and downloaded after ~20 pings. */
        if (fw_state == CC_FW_IDLE && ++ping_count >= 20)
            fw_state = CC_FW_STAGED;
        pw_u8(w, fw_state == CC_FW_STAGED || fw_state == CC_FW_AVAILABLE ? CC_FLAG_UPDATE : 0);
        break;

    case CC_SLEEP:
        finish_generation(true);
        break;

    case CC_SYSINFO: {
        char line[48];
        unsigned up = (unsigned)((clock() - boot_time) / CLOCKS_PER_SEC);
        uint8_t n = 0;
        for (uint8_t i = 0; i < DEMO_CHATS; i++)
            n += chats[i].used;
        pw_text(w, "Firmware\t0.1.0 (demo)\n");
        pw_text(w, "Responder\tsimulated on calculator\n");
        pw_text(w, "Chip\t-\nFlash\t-\nPSRAM\t-\nFree heap\t-\n");
        snprintf(line, sizeof line, "Uptime\t%us\n", up);
        pw_text(w, line);
        snprintf(line, sizeof line, "AI model\t%s\n", models[model_idx]);
        pw_text(w, line);
        snprintf(line, sizeof line, "Stored chats\t%u/%u\n", n, DEMO_CHATS);
        pw_text(w, line);
        break;
    }

    case CC_NET_STATUS:
        if (wifi_state == CC_WIFI_CONNECTING && ++connect_polls >= 3) {
            wifi_state = CC_WIFI_CONNECTED;
            wifi_rssi = -55;
        }
        pw_u8(w, wifi_state);
        pw_u8(w, (uint8_t)wifi_rssi);
        pw_str(w, wifi_state == CC_WIFI_CONNECTED ||
                  wifi_state == CC_WIFI_CONNECTING ? wifi_ssid : "");
        pw_str(w, wifi_state == CC_WIFI_CONNECTED ? "192.168.1.42" : "");
        break;

    case CC_NET_SCAN: {
        uint8_t start = pr_u8(&r);
        if (start) {
            scanning = true;
            scan_polls = 0;
        } else if (scanning && ++scan_polls >= 3) {
            scanning = false;
        }
        pw_u8(w, scanning ? CC_SCAN_RUNNING : CC_SCAN_DONE);
        if (scanning) {
            pw_u8(w, 0);
            break;
        }
        pw_u8(w, (uint8_t)SCAN_COUNT);
        for (uint8_t i = 0; i < SCAN_COUNT; i++) {
            pw_u8(w, (uint8_t)scan_list[i].rssi);
            pw_u8(w, scan_list[i].secure);
            pw_lstr(w, scan_list[i].ssid);
        }
        break;
    }

    case CC_NET_SAVED:
        pw_u8(w, saved_count);
        for (uint8_t i = 0; i < saved_count; i++) {
            pw_u8(w, i);
            pw_u8(w, i + 1);
            pw_lstr(w, saved[i]);
        }
        break;

    case CC_NET_FORGET: {
        uint8_t idx = pr_u8(&r);
        if (r.err || idx >= saved_count) {
            err(w, CC_ERR_NOT_FOUND, "No such network", rtype);
            break;
        }
        if (!strcmp(saved[idx], wifi_ssid) &&
            wifi_state == CC_WIFI_CONNECTED) {
            wifi_state = CC_WIFI_NO_PROFILE;
            wifi_ssid[0] = '\0';
        }
        for (uint8_t i = idx; i + 1 < saved_count; i++)
            strcpy(saved[i], saved[i + 1]);
        saved_count--;
        break;
    }

    case CC_PAIR: {
        uint8_t action = pr_u8(&r);
        if (action == CC_PAIR_ACT_START) {
            if (wifi_state != CC_WIFI_CONNECTED) {
                err(w, CC_ERR_NO_WIFI, "Connect to Wi-Fi first.", rtype);
                break;
            }
            pair_state = CC_PAIR_WAITING;
            pair_polls = 0;
        } else if (action == CC_PAIR_ACT_CANCEL && pair_state == CC_PAIR_WAITING) {
            pair_state = CC_PAIR_NONE;
        } else if (action == CC_PAIR_ACT_FORGET) {
            pair_state = CC_PAIR_NONE;
        } else if (action == CC_PAIR_ACT_REGISTER) {
            char name[CC_MAX_TITLE + 1], pin[16];
            pr_lstr(&r, name, sizeof name);
            pr_lstr(&r, pin, sizeof pin);
            if (wifi_state != CC_WIFI_CONNECTED) {
                err(w, CC_ERR_NO_WIFI, "Connect to Wi-Fi first.", rtype);
                break;
            }
            /* Demo: the demo ESP32 "has the enrollment key", so an empty PIN
             * works; so does any 8-digit PIN except 00000000. */
            pair_state = !pin[0] || (strlen(pin) == 8 && strcmp(pin, "00000000")) ?
                         CC_PAIR_PAIRED : CC_PAIR_FAILED;
        } else if (pair_state == CC_PAIR_WAITING && ++pair_polls >= 6) {
            pair_state = CC_PAIR_PAIRED;     /* "approved" after ~6 s */
        }
        pw_u8(w, pair_state);
        pw_str(w, pair_state == CC_PAIR_WAITING ? "D3M-0K7" : "");
        pw_str(w, pair_state == CC_PAIR_PAIRED ? "Demo CE" : "");
        pw_str(w, pair_state == CC_PAIR_WAITING ? "Approve this code on the dashboard." :
                  pair_state == CC_PAIR_PAIRED ? "Paired." :
                  pair_state == CC_PAIR_FAILED ? "Wrong setup PIN. 4 tries left this hour." : "");
        pw_u8(w, CC_PAIR_FLAG_KEY);
        break;
    }

    case CC_FW_STATUS: {
        uint8_t action = pr_u8(&r);
        if (action == CC_FW_ACT_CHECK && fw_state != CC_FW_STAGED) {
            fw_state = CC_FW_AVAILABLE;
        } else if (action == CC_FW_ACT_INSTALL && fw_state == CC_FW_STAGED) {
            fw_state = CC_FW_READY;
        } else if (action == CC_FW_ACT_INSTALL && fw_state == CC_FW_AVAILABLE) {
            fw_state = CC_FW_DOWNLOADING;
            fw_pct = 0;
        } else if (fw_state == CC_FW_DOWNLOADING) {
            fw_pct = fw_pct >= 90 ? 100 : (uint8_t)(fw_pct + 10);
            if (fw_pct == 100)
                fw_state = CC_FW_READY;
        } else if (fw_state == CC_FW_READY) {
            fw_state = CC_FW_CURRENT;        /* "rebooted" into it */
        }
        pw_u8(w, fw_state);
        pw_u8(w, fw_state == CC_FW_READY ? 100 : fw_pct);
        pw_str(w, fw_state == CC_FW_CURRENT ? "0.2.1" : "0.2.0");
        pw_str(w, fw_state == CC_FW_IDLE ? "" : "0.2.1");
        pw_str(w, fw_state == CC_FW_AVAILABLE ? "Version 0.2.1 is available." :
                  fw_state == CC_FW_STAGED ? "Version 0.2.1 is downloaded. Install when ready." :
                  fw_state == CC_FW_DOWNLOADING ? "Downloading..." :
                  fw_state == CC_FW_READY ? "Installed. Restarting..." :
                  fw_state == CC_FW_CURRENT ? "Up to date." : "");
        break;
    }

    case CC_FACTORY_RESET: {
        uint16_t n;
        const uint8_t *word = pr_rest(&r, &n);
        if (n != 5 || memcmp(word, "ERASE", 5) != 0) {
            err(w, CC_ERR_BAD_PAYLOAD, "Confirmation word missing.", rtype);
            break;
        }
        initialised = false;     /* next open starts from scratch */
        pair_state = CC_PAIR_NONE;
        fw_state = CC_FW_IDLE;
        break;
    }

    case CC_NET_CONNECT: {
        char ssid[CC_MAX_SSID + 1], pass[CC_MAX_WIFI_PASS + 1];
        pr_lstr(&r, ssid, sizeof ssid);
        pr_lstr(&r, pass, sizeof pass);
        if (r.err || !ssid[0]) {
            err(w, CC_ERR_BAD_PAYLOAD, "Bad network request", rtype);
            break;
        }
        strcpy(wifi_ssid, ssid);
        bool secure = true;
        for (uint8_t i = 0; i < SCAN_COUNT; i++)
            if (!strcmp(scan_list[i].ssid, ssid))
                secure = scan_list[i].secure;
        if (secure && strlen(pass) < 8) {
            wifi_state = CC_WIFI_FAILED;
            break;
        }
        wifi_state = CC_WIFI_CONNECTING;
        connect_polls = 0;
        bool known = false;
        for (uint8_t i = 0; i < saved_count; i++)
            known |= !strcmp(saved[i], ssid);
        if (!known && saved_count < CC_MAX_SAVED_NETS)
            strcpy(saved[saved_count++], ssid);
        break;
    }

    case CC_CHAT_LIST: {
        uint8_t page = pr_u8(&r);
        uint8_t total = 0, count = 0;
        /* Newest first. */
        demo_chat_t *order[DEMO_CHATS];
        for (uint8_t i = 0; i < DEMO_CHATS; i++)
            if (chats[i].used)
                order[total++] = &chats[i];
        for (uint8_t i = 1; i < total; i++)
            for (uint8_t j = i; j > 0 && order[j]->id > order[j - 1]->id; j--) {
                demo_chat_t *t = order[j];
                order[j] = order[j - 1];
                order[j - 1] = t;
            }
        uint8_t first = page * CC_CHAT_PAGE_SIZE;
        if (first < total)
            count = total - first;
        if (count > CC_CHAT_PAGE_SIZE)
            count = CC_CHAT_PAGE_SIZE;
        pw_u8(w, total);
        pw_u8(w, page);
        pw_u8(w, count);
        for (uint8_t i = 0; i < count; i++) {
            pw_u16(w, order[first + i]->id);
            pw_lstr(w, order[first + i]->title);
        }
        break;
    }

    case CC_CHAT_READ: {
        uint16_t id = pr_u16(&r);
        uint16_t off = pr_u16(&r);
        demo_chat_t *c = chat_find(id);
        if (r.err || !c) {
            err(w, CC_ERR_NOT_FOUND, "Chat not found", rtype);
            break;
        }
        if (off > c->len)
            off = c->len;
        uint16_t n = c->len - off;
        if (n > CC_CHUNK_SIZE)
            n = CC_CHUNK_SIZE;
        pw_u16(w, c->len);
        pw_u16(w, off);
        pw_bytes(w, c->tr + off, n);
        break;
    }

    case CC_CHAT_RENAME: {
        uint16_t id = pr_u16(&r);
        char title[CC_MAX_TITLE + 1];
        pr_lstr(&r, title, sizeof title);
        demo_chat_t *c = chat_find(id);
        if (r.err || !c) {
            err(w, CC_ERR_NOT_FOUND, "Chat not found", rtype);
            break;
        }
        strcpy(c->title, title[0] ? title : "Untitled");
        break;
    }

    case CC_CHAT_DELETE: {
        uint16_t id = pr_u16(&r);
        demo_chat_t *c = chat_find(id);
        if (r.err || !c) {
            err(w, CC_ERR_NOT_FOUND, "Chat not found", rtype);
            break;
        }
        if (gen_active && gen_chat == (int8_t)(c - chats))
            gen_active = false;
        c->used = false;
        break;
    }

    case CC_PROMPT: {
        uint16_t chat_id = pr_u16(&r);
        uint16_t n;
        const uint8_t *text = pr_rest(&r, &n);
        static char prompt[CC_MAX_PROMPT + 1];

        if (r.err || n == 0 || n > CC_MAX_PROMPT) {
            err(w, CC_ERR_BAD_PAYLOAD, "Bad prompt", rtype);
            break;
        }
        if (wifi_state != CC_WIFI_CONNECTED) {
            err(w, CC_ERR_NO_WIFI, "Wi-Fi not connected", rtype);
            break;
        }
        if (gen_active) {
            err(w, CC_ERR_BUSY, "Still answering", rtype);
            break;
        }
        memcpy(prompt, text, n);
        prompt[n] = '\0';

        demo_chat_t *c = chat_id ? chat_find(chat_id) : NULL;
        if (!c)
            c = chat_new(prompt);
        chat_append_msg(c, CC_ROLE_USER, prompt);
        gen_chat = (int8_t)(c - chats);
        compose_reply(prompt);
        pw_u16(w, c->id);
        break;
    }

    case CC_STREAM: {
        uint16_t off = pr_u16(&r);
        uint8_t flags = 0;

        if (!gen_exists) {
            pw_u8(w, CC_STREAM_IDLE | CC_STREAM_DONE);
            pw_u16(w, 0);
            break;
        }
        if (gen_active) {
            gen_shown += streaming_on ? DEMO_REVEAL : gen_len;
            if (gen_shown >= gen_len) {
                gen_shown = gen_len;
                finish_generation(false);
            }
        }
        if (off > gen_shown)
            off = gen_shown;
        uint16_t n = gen_shown - off;
        if (n > CC_CHUNK_SIZE)
            n = CC_CHUNK_SIZE;
        if (!gen_active && off + n == gen_shown)
            flags |= CC_STREAM_DONE;
        pw_u8(w, flags);
        pw_u16(w, off);
        pw_bytes(w, gen + off, n);
        break;
    }

    case CC_CANCEL:
        finish_generation(true);
        break;

    case CC_SETTING_GET:
    case CC_SETTING_SET: {
        uint8_t key = pr_u8(&r);
        uint16_t n;
        const uint8_t *val = pr_rest(&r, &n);
        char v[24];

        if (n >= sizeof v)
            n = sizeof v - 1;
        memcpy(v, val, n);
        v[n] = '\0';

        if (type == CC_SETTING_SET) {
            if (key == CC_SET_MODEL) {
                for (uint8_t i = 0; i < 3; i++)
                    if (!strcmp(v, models[i]))
                        model_idx = i;
            } else if (key == CC_SET_SLEEP_MIN) {
                int m = 0;
                for (char *p = v; *p >= '0' && *p <= '9'; p++)
                    m = m * 10 + (*p - '0');
                if (m >= 1 && m <= 120)
                    sleep_min = (uint8_t)m;
            } else if (key == CC_SET_STREAMING) {
                streaming_on = v[0] == '1';
            } else {
                err(w, CC_ERR_BAD_PAYLOAD, "Unknown setting", rtype);
                break;
            }
        }

        pw_u8(w, key);
        switch (key) {
        case CC_SET_MODEL:
            pw_text(w, models[model_idx]);
            break;
        case CC_SET_MODEL_OPTIONS:
            pw_text(w, "demo-fast\ndemo-balanced\ndemo-precise");
            break;
        case CC_SET_SLEEP_MIN:
            snprintf(v, sizeof v, "%u", sleep_min);
            pw_text(w, v);
            break;
        case CC_SET_STREAMING:
            pw_text(w, streaming_on ? "1" : "0");
            break;
        default:
            err(w, CC_ERR_BAD_PAYLOAD, "Unknown setting", rtype);
            break;
        }
        break;
    }

    default:
        err(w, CC_ERR_UNKNOWN_TYPE, "Unknown request", rtype);
        break;
    }
}

/* ---- transport ------------------------------------------------------- */

static bool d_open(void)
{
    if (!initialised)
        demo_init();
    frame_parser_reset(&in);
    out_len = out_pos = 0;
    have_last = false;
    return true;
}

static void d_close(void)
{
}

static void d_wake(void)
{
}

static void on_frame(void)
{
    uint8_t type = FRAME_TYPE(&in);
    uint8_t seq  = FRAME_SEQ(&in);

    /* Duplicate request (calculator retry): resend the cached reply. */
    if (have_last && type != CC_HELLO && seq == last_seq &&
        type == last_type) {
        out_pos = 0;
        return;
    }

    pw_t w;
    uint8_t rtype;
    pw_init(&w, resp, sizeof resp);
    handle(type, FRAME_PAYLOAD(&in), FRAME_LEN(&in), &rtype, &w);
    out_len = frame_encode(out, rtype, seq, resp, w.len);
    out_pos = 0;

    last_seq = seq;
    last_type = type;
    have_last = true;
}

static bool d_write(const uint8_t *data, size_t len)
{
    while (len--) {
        if (frame_parser_feed(&in, *data++)) {
            on_frame();
            frame_parser_reset(&in);
        }
    }
    return true;
}

static int d_read(void)
{
    if (out_pos >= out_len)
        return -1;
    return out[out_pos++];
}

const transport_t transport_demo = {
    .name  = "Demo",
    .open  = d_open,
    .close = d_close,
    .wake  = d_wake,
    .write = d_write,
    .read  = d_read,
};
