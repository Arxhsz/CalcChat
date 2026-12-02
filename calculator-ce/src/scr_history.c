/* Chat history: list, open, rename, delete. Chats live on the ESP32. */
#include <stdio.h>
#include <string.h>
#include <ti/getcsc.h>
#include "app.h"
#include "payload.h"
#include "screens.h"
#include "ui.h"

typedef struct {
    uint16_t id;
    char     title[CC_MAX_TITLE + 1];
} chat_entry_t;

static chat_entry_t entries[CC_MAX_SAVED_CHATS];
static uint8_t entry_count;

static bool load_list(char *err, uint16_t errcap)
{
    link_reply_t r;
    uint8_t page = 0;

    entry_count = 0;
    if (!app_ensure_link()) {
        snprintf(err, errcap, "ESP32 not responding.");
        return false;
    }

    ui_busy("Loading chats...");

    for (; page < 4; page++) {
        link_status_t st = link_request(CC_CHAT_LIST, &page, 1, &r);
        if (st != LINK_OK) {
            snprintf(err, errcap, "%s", link_error_text(st, &r));
            return false;
        }
        pr_t pr;
        pr_init(&pr, r.data, r.len);
        uint8_t total = pr_u8(&pr);
        (void)pr_u8(&pr);
        uint8_t count = pr_u8(&pr);

        for (uint8_t i = 0; i < count && entry_count < CC_MAX_SAVED_CHATS; i++) {
            chat_entry_t *e = &entries[entry_count];
            e->id = pr_u16(&pr);
            pr_lstr(&pr, e->title, sizeof e->title);
            if (pr.err)
                break;
            if (!e->title[0])
                strcpy(e->title, "Untitled");
            entry_count++;
        }
        if (pr.err || count == 0 || entry_count >= total)
            break;
    }
    return true;
}

static const char *label(uint16_t i, void *ctx, const char **right)
{
    (void)ctx;
    *right = NULL;
    return entries[i].title;
}

void scr_history(void)
{
    uint16_t sel = 0, top = 0;
    char err[48] = "";
    bool reload = true;

    for (;;) {
        if (reload) {
            err[0] = '\0';
            load_list(err, sizeof err);
            reload = false;
            if (sel >= entry_count)
                sel = entry_count ? entry_count - 1 : 0;
        }

        ui_begin_frame();
        ui_header("Chat History");
        if (err[0]) {
            ui_wrap(UI_MARGIN, UI_BODY_Y + 20, UI_COLS, 4, err, C_ERROR);
        } else if (!entry_count) {
            ui_text_center(UI_BODY_Y + 40, "No saved chats yet.", C_MUTED);
            ui_text_center(UI_BODY_Y + 56, "Press [graph] to start one.", C_MUTED);
        } else {
            ui_list(UI_BODY_Y + 4, UI_BODY_H / UI_ROW_H, entry_count, sel,
                    &top, label, NULL);
        }
        ui_softkeys("Back", "Rename", "Delete", "Reload",
                    entry_count ? "Open" : "New");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        switch (k) {
        case sk_Yequ:
        case sk_Clear:
            return;
        case sk_Up:
            if (sel)
                sel--;
            break;
        case sk_Down:
            if (sel + 1 < entry_count)
                sel++;
            break;
        case sk_Trace:
            reload = true;
            break;
        case sk_Enter:
        case sk_Graph:
            if (entry_count)
                scr_chat(entries[sel].id, entries[sel].title);
            else
                scr_chat(0, NULL);
            reload = true;
            break;
        case sk_Window: {
            if (!entry_count)
                break;
            char title[CC_MAX_TITLE + 1];
            strcpy(title, entries[sel].title);
            if (!ui_prompt_text("Rename Chat", "New name for this chat:",
                                title, sizeof title, false))
                break;
            uint8_t pl[CC_MAX_TITLE + 4];
            pw_t w;
            pw_init(&w, pl, sizeof pl);
            pw_u16(&w, entries[sel].id);
            pw_lstr(&w, title);
            link_reply_t r;
            link_status_t st = link_request(CC_CHAT_RENAME, pl, w.len, &r);
            if (st != LINK_OK)
                ui_message("Rename failed", link_error_text(st, &r));
            reload = true;
            break;
        }
        case sk_Zoom:
        case sk_Del: {
            if (!entry_count)
                break;
            char q[80];
            snprintf(q, sizeof q, "Delete \"%s\"? This cannot be undone.",
                     entries[sel].title);
            if (!ui_confirm("Delete Chat", q))
                break;
            uint8_t pl[2] = { (uint8_t)(entries[sel].id & 0xFF),
                              (uint8_t)(entries[sel].id >> 8) };
            link_reply_t r;
            link_status_t st = link_request(CC_CHAT_DELETE, pl, 2, &r);
            if (st != LINK_OK)
                ui_message("Delete failed", link_error_text(st, &r));
            reload = true;
            break;
        }
        default:
            break;
        }
    }
}
