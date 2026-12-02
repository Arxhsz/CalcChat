/*
 * Conversation screen.
 *
 * The transcript uses the protocol's flat format: each message starts
 * with a role byte (CC_ROLE_USER, CC_ROLE_ASSISTANT, or the local-only
 * ROLE_LOCAL_ERROR). Older messages are dropped when the buffer fills;
 * the ESP32 keeps the full history.
 */
#include <string.h>
#include <graphx.h>
#include <ti/getcsc.h>
#include "app.h"
#include "input.h"
#include "payload.h"
#include "screens.h"
#include "ui.h"
#include "wrap.h"

enum line_kind {
    K_SPACER = 0,
    K_LABEL_USER,
    K_LABEL_AI,
    K_USER,
    K_AI,
    K_ERR
};

typedef struct {
    uint16_t start;
    uint8_t  len;
    uint8_t  kind;
} cline_t;

#define INPUT_ROWS   2
#define INPUT_H      (INPUT_ROWS * UI_LINE_H + 6)
#define INPUT_Y      (UI_FOOTER_Y - INPUT_H - 4)
#define TR_Y         UI_BODY_Y
#define TR_ROWS      ((INPUT_Y - 4 - TR_Y) / UI_LINE_H)
#define USER_COLS    (UI_COLS - 6)
#define AI_COLS      (UI_COLS - 1)
#define USER_X       40

static char     tr[TRANSCRIPT_MAX];
static uint16_t tr_len;
static cline_t  lines[TRANSCRIPT_LINES];
static uint16_t line_count;

static char     prompt_buf[CC_MAX_PROMPT + 1];
static uint8_t  req[CC_MAX_PAYLOAD];

static uint16_t chat_id;
static char     chat_title[CC_MAX_TITLE + 1];
static bool     streaming;
static bool     got_first_chunk;
static uint16_t stream_off;
static clock_t  last_poll;
static bool     poll_now;
static uint16_t top_line;
static bool     follow;

static bool is_role(char c)
{
    return c == CC_ROLE_USER || c == CC_ROLE_ASSISTANT ||
           c == ROLE_LOCAL_ERROR;
}

/* ---- transcript buffer ------------------------------------------------ */

static void drop_oldest_message(void)
{
    uint16_t i = 1;
    while (i < tr_len && !is_role(tr[i]))
        i++;
    if (i >= tr_len) {
        tr_len = 0;
        return;
    }
    memmove(tr, tr + i, tr_len - i);
    tr_len -= i;
}

static void make_room(uint16_t n)
{
    while (tr_len && tr_len + n > TRANSCRIPT_MAX) {
        uint16_t before = tr_len;
        drop_oldest_message();
        if (tr_len == before)
            break;
        /* Only one (huge) message left: cut its oldest text. */
        if (tr_len + n > TRANSCRIPT_MAX && tr_len > 1 &&
            !memchr(tr + 1, CC_ROLE_USER, tr_len - 1) &&
            !memchr(tr + 1, CC_ROLE_ASSISTANT, tr_len - 1)) {
            uint16_t cut = tr_len + n - TRANSCRIPT_MAX;
            if (cut > tr_len - 1)
                cut = tr_len - 1;
            memmove(tr + 1, tr + 1 + cut, tr_len - 1 - cut);
            tr_len -= cut;
        }
    }
}

/* Append text from the network; never lets it forge role bytes. */
static void tr_append_text(const char *s, uint16_t n)
{
    if (n > TRANSCRIPT_MAX / 2)
        n = TRANSCRIPT_MAX / 2;
    make_room(n);
    for (uint16_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '\r')
            c = ' ';
        else if ((c < 0x20 && c != '\n') || c > 0x7E)
            c = (c == '\t') ? ' ' : '?';
        tr[tr_len++] = c;
    }
}

static void tr_append_msg(uint8_t role, const char *s, uint16_t n)
{
    make_room(1);
    tr[tr_len++] = (char)role;
    tr_append_text(s, n);
}

/* ---- layout ----------------------------------------------------------- */

static bool add_line(uint16_t start, uint8_t len, uint8_t kind)
{
    if (line_count >= TRANSCRIPT_LINES)
        return false;
    lines[line_count].start = start;
    lines[line_count].len = len;
    lines[line_count].kind = kind;
    line_count++;
    return true;
}

static bool layout_once(void)
{
    uint16_t i = 0;
    line_count = 0;

    while (i < tr_len) {
        uint8_t role = CC_ROLE_ASSISTANT;
        if (is_role(tr[i]))
            role = (uint8_t)tr[i++];

        uint16_t end = i;
        while (end < tr_len && !is_role(tr[end]))
            end++;

        uint8_t kind = role == CC_ROLE_USER ? K_USER :
                       role == CC_ROLE_ASSISTANT ? K_AI : K_ERR;
        uint16_t cols = role == CC_ROLE_USER ? USER_COLS : AI_COLS;

        if (line_count && !add_line(0, 0, K_SPACER))
            return false;
        if (kind == K_USER && !add_line(0, 0, K_LABEL_USER))
            return false;
        if (kind == K_AI && !add_line(0, 0, K_LABEL_AI))
            return false;

        if (i == end && !add_line(i, 0, kind))
            return false;

        while (i < end) {
            uint16_t adv;
            uint16_t len = wrap_next(tr + i, end - i, cols, &adv);
            if (!add_line(i, (uint8_t)len, kind))
                return false;
            i += adv;
        }
        i = end;
    }
    return true;
}

static void layout(void)
{
    while (!layout_once() && tr_len)
        drop_oldest_message();

    if (follow || top_line + TR_ROWS > line_count) {
        top_line = line_count > TR_ROWS ? line_count - TR_ROWS : 0;
    }
}

/* ---- drawing ---------------------------------------------------------- */

static void draw(const textfield_t *tf)
{
    static uint8_t anim;

    ui_begin_frame();

    char head[CC_MAX_TITLE + 12];
    strcpy(head, chat_title);
    ui_header(head);

    if (line_count == 0) {
        ui_text_center(TR_Y + 40, "Ask anything.", C_TEXT);
        ui_text_center(TR_Y + 62, "[alpha] switches abc / ABC / 123", C_MUTED);
        ui_text_center(TR_Y + 74, "[0] or [X,T,0,n] types a space", C_MUTED);
        ui_text_center(TR_Y + 86, "[enter] sends   [up]/[down] scroll", C_MUTED);
    }

    for (uint8_t r = 0; r < TR_ROWS; r++) {
        uint16_t li = top_line + r;
        if (li >= line_count)
            break;
        const cline_t *l = &lines[li];
        int y = TR_Y + r * UI_LINE_H;

        switch (l->kind) {
        case K_LABEL_USER:
            gfx_SetColor(C_BUBBLE);
            gfx_FillRectangle(USER_X, y, UI_W - UI_MARGIN - USER_X, UI_LINE_H);
            ui_text(USER_X + 6, y + 1, "You", C_ACCENT);
            break;
        case K_LABEL_AI:
            ui_text(UI_MARGIN, y + 1, "CalcChat", C_ACCENT);
            break;
        case K_USER:
            gfx_SetColor(C_BUBBLE);
            gfx_FillRectangle(USER_X, y, UI_W - UI_MARGIN - USER_X, UI_LINE_H);
            ui_text_n(USER_X + 6, y + 1, tr + l->start, l->len, C_TEXT);
            break;
        case K_AI:
            ui_text_n(UI_MARGIN, y + 1, tr + l->start, l->len, C_TEXT);
            break;
        case K_ERR:
            ui_text_n(UI_MARGIN, y + 1, tr + l->start, l->len, C_ERROR);
            break;
        default:
            break;
        }

        /* Streaming caret after the newest text. */
        if (streaming && li == line_count - 1 && l->kind == K_AI) {
            int cx = UI_MARGIN + l->len * UI_CHAR_W + 1;
            if ((anim++ >> 2) & 1) {
                gfx_SetColor(C_ACCENT);
                gfx_FillRectangle(cx, y + 1, 6, 8);
            }
        }
    }

    if (streaming && !got_first_chunk)
        ui_text_right(UI_W - UI_MARGIN, INPUT_Y - 12, "thinking...", C_MUTED);

    /* Scroll bar. */
    if (line_count > TR_ROWS) {
        int track = TR_ROWS * UI_LINE_H;
        int bar = track * TR_ROWS / line_count;
        if (bar < 6)
            bar = 6;
        int by = TR_Y + (track - bar) * top_line / (line_count - TR_ROWS);
        gfx_SetColor(C_MUTED);
        gfx_FillRectangle(UI_W - 3, by, 2, bar);
    }

    tf_draw(tf, UI_MARGIN, INPUT_Y, UI_COLS - 1, INPUT_ROWS, true);

    char count[12];
    uint16_t left = CC_MAX_PROMPT - tf->len;
    if (left < 60) {
        count[0] = '\0';
        uint16_t v = left;
        char tmp[6];
        uint8_t n = 0;
        do {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        } while (v);
        for (uint8_t i = 0; i < n; i++)
            count[i] = tmp[n - 1 - i];
        count[n] = '\0';
        ui_text_right(UI_W - UI_MARGIN - 4, INPUT_Y - 12, count, C_WARN);
    }

    ui_softkeys("Back", "New", tf_mode_label(tf), streaming ? "Stop" : "",
                "Send");
    ui_end_frame();
}

/* ---- protocol actions ------------------------------------------------- */

static void local_error(const char *msg)
{
    tr_append_msg(ROLE_LOCAL_ERROR, msg, (uint16_t)strlen(msg));
}

static void send_prompt(textfield_t *tf)
{
    if (streaming || tf->len == 0)
        return;

    if (!app_ensure_link()) {
        local_error("ESP32 not responding. Check the link in Settings.");
        return;
    }

    pw_t w;
    pw_init(&w, req, sizeof req);
    pw_u16(&w, chat_id);
    pw_bytes(&w, tf->buf, tf->len);

    link_reply_t r;
    link_status_t st = link_request(CC_PROMPT, req, w.len, &r);
    if (st != LINK_OK) {
        local_error(link_error_text(st, &r));
        return;
    }

    pr_t pr;
    pr_init(&pr, r.data, r.len);
    uint16_t id = pr_u16(&pr);
    if (!pr.err)
        chat_id = id;

    if (!strcmp(chat_title, "New chat")) {
        uint8_t n = tf->len < 24 ? (uint8_t)tf->len : 24;
        memcpy(chat_title, tf->buf, n);
        chat_title[n] = '\0';
    }

    tr_append_msg(CC_ROLE_USER, tf->buf, tf->len);
    tr_append_msg(CC_ROLE_ASSISTANT, "", 0);
    tf_clear(tf);

    streaming = true;
    got_first_chunk = false;
    stream_off = 0;
    poll_now = true;
    follow = true;
}

static void stream_poll(void)
{
    uint8_t pl[2] = { (uint8_t)(stream_off & 0xFF), (uint8_t)(stream_off >> 8) };
    link_reply_t r;

    last_poll = clock();
    poll_now = false;

    link_status_t st = link_request(CC_STREAM, pl, sizeof pl, &r);
    if (st == LINK_REMOTE_ERROR) {
        streaming = false;
        local_error(link_error_text(st, &r));
        return;
    }
    if (st != LINK_OK) {
        if (TICKS_SINCE(g_link.last_ok) > MS_TO_TICKS(CC_LINK_TIMEOUT_MS)) {
            streaming = false;
            g_link.up = false;
            local_error("Connection lost. Reply incomplete.");
        }
        return;
    }

    pr_t pr;
    pr_init(&pr, r.data, r.len);
    uint8_t flags = pr_u8(&pr);
    uint16_t off = pr_u16(&pr);
    uint16_t n;
    const uint8_t *data = pr_rest(&pr, &n);

    if (pr.err)
        return;

    if (off == stream_off && n) {
        if (flags & CC_STREAM_ERROR) {
            tr_append_msg(ROLE_LOCAL_ERROR, (const char *)data, n);
        } else {
            tr_append_text((const char *)data, n);
            got_first_chunk = true;
        }
        stream_off += n;
        if (n >= CC_CHUNK_SIZE)
            poll_now = true;
    }

    if ((flags & (CC_STREAM_DONE | CC_STREAM_IDLE)) && !poll_now) {
        streaming = false;
        if (flags & CC_STREAM_TRUNCATED)
            local_error("(Reply was cut off at the length limit.)");
    }
}

static void cancel_stream(void)
{
    if (!streaming)
        return;
    link_reply_t r;
    link_request(CC_CANCEL, NULL, 0, &r);
    streaming = false;
    tr_append_text(" [stopped]", 10);
}

static bool load_chat(uint16_t id)
{
    uint8_t pl[4];
    link_reply_t r;
    uint16_t off = 0, total = 0;
    bool first = true;

    ui_busy("Loading chat...");
    tr_len = 0;

    for (uint8_t guard = 0; guard < 200; guard++) {
        pl[0] = (uint8_t)(id & 0xFF);
        pl[1] = (uint8_t)(id >> 8);
        pl[2] = (uint8_t)(off & 0xFF);
        pl[3] = (uint8_t)(off >> 8);

        link_status_t st = link_request(CC_CHAT_READ, pl, sizeof pl, &r);
        if (st != LINK_OK) {
            local_error(link_error_text(st, &r));
            return false;
        }

        pr_t pr;
        pr_init(&pr, r.data, r.len);
        total = pr_u16(&pr);
        uint16_t got_off = pr_u16(&pr);
        uint16_t n;
        const uint8_t *data = pr_rest(&pr, &n);
        if (pr.err || got_off != off)
            return false;

        /* Only the tail fits: jump ahead after learning the size. */
        if (first && total > TRANSCRIPT_MAX - 256) {
            first = false;
            off = total - (TRANSCRIPT_MAX - 256);
            continue;
        }
        first = false;

        /* Role bytes are trusted here; other control bytes are cleaned. */
        for (uint16_t i = 0; i < n && tr_len < TRANSCRIPT_MAX; i++) {
            char c = (char)data[i];
            if (c != CC_ROLE_USER && c != CC_ROLE_ASSISTANT &&
                ((c < 0x20 && c != '\n') || c > 0x7E))
                c = '?';
            tr[tr_len++] = c;
        }
        off += n;
        if (n == 0 || off >= total)
            break;
    }

    /* Drop a partial first message. */
    if (tr_len && !is_role(tr[0])) {
        uint16_t i = 0;
        while (i < tr_len && !is_role(tr[i]))
            i++;
        memmove(tr, tr + i, tr_len - i);
        tr_len -= i;
    }
    return true;
}

/* ---- screen ----------------------------------------------------------- */

void scr_chat(uint16_t id, const char *title)
{
    textfield_t tf;
    bool dirty = true;
    clock_t last_anim = clock();

    tf_init(&tf, prompt_buf, sizeof prompt_buf);
    tr_len = 0;
    chat_id = id;
    streaming = false;
    follow = true;
    top_line = 0;
    strncpy(chat_title, title && title[0] ? title : "New chat", CC_MAX_TITLE);
    chat_title[CC_MAX_TITLE] = '\0';

    if (id)
        load_chat(id);
    layout();

    for (;;) {
        if (streaming && (poll_now ||
            TICKS_SINCE(last_poll) >= MS_TO_TICKS(CC_POLL_MS))) {
            uint16_t before = tr_len;
            bool was = streaming;
            stream_poll();
            if (tr_len != before || was != streaming) {
                layout();
                dirty = true;
            }
        }

        if (streaming && TICKS_SINCE(last_anim) >= MS_TO_TICKS(120)) {
            last_anim = clock();
            dirty = true;
        }

        if (dirty) {
            draw(&tf);
            dirty = false;
        }

        uint8_t k = ui_poll_key();
        if (!k)
            continue;
        dirty = true;

        switch (k) {
        case sk_Yequ:
            cancel_stream();
            return;
        case sk_Window:
            cancel_stream();
            tr_len = 0;
            chat_id = 0;
            strcpy(chat_title, "New chat");
            tf_clear(&tf);
            follow = true;
            layout();
            continue;
        case sk_Zoom:
            tf_key(&tf, sk_Alpha);
            continue;
        case sk_Trace:
            cancel_stream();
            layout();
            continue;
        case sk_Graph:
            k = sk_Enter;
            break;
        case sk_Up:
            top_line = top_line > 3 ? top_line - 3 : 0;
            follow = false;
            continue;
        case sk_Down:
            top_line += 3;
            if (top_line + TR_ROWS >= line_count) {
                top_line = line_count > TR_ROWS ? line_count - TR_ROWS : 0;
                follow = true;
            }
            continue;
        default:
            break;
        }

        uint8_t res = tf_key(&tf, k);
        if (res == INPUT_SUBMIT) {
            send_prompt(&tf);
            layout();
        } else if (res == INPUT_CANCEL && !streaming) {
            return;
        }
    }
}
