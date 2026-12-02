/*
 * First-run setup, entirely on the calculator:
 *   Welcome -> Wi-Fi -> name this calculator -> done.
 * The ESP32 registers itself with the gateway using the name and its
 * built-in enrollment key. No website, no URL, no code to type.
 * Only an ESP32 without the key (never flashed with the owner's own build)
 * asks for the owner's 8-digit setup PIN instead.
 */
#include <graphx.h>
#include <stdio.h>
#include <string.h>
#include <ti/getcsc.h>
#include "app.h"
#include "input.h"
#include "screens.h"
#include "ui.h"

static void step_frame(uint8_t step, const char *title)
{
    char h[32];
    ui_begin_frame();
    snprintf(h, sizeof h, "Setup  %u of 2", step);
    ui_header(h);
    ui_text_scale(2);
    ui_text_center(UI_BODY_Y + 14, title, C_TEXT);
    ui_text_scale(1);
}

static bool welcome(void)
{
    for (;;) {
        ui_begin_frame();
        ui_header("Welcome");
        ui_text_scale(3);
        int x = (UI_W - 8 * 24) / 2;
        ui_text(x, UI_BODY_Y + 22, "Calc", C_TEXT);
        ui_text(x + 96, UI_BODY_Y + 22, "Chat", C_ACCENT);
        ui_text_scale(1);
        ui_text_center(UI_BODY_Y + 60, "Let's get you set up.", C_TEXT);
        ui_text_center(UI_BODY_Y + 80, "1. Connect to Wi-Fi", C_MUTED);
        ui_text_center(UI_BODY_Y + 92, "2. Name this calculator", C_MUTED);
        ui_text_center(UI_BODY_Y + 104, "That's it.", C_MUTED);
        ui_text_center(UI_BODY_Y + 128, "Press [enter] to start.", C_ACCENT);
        ui_softkeys("Later", "", "", "", "Start");
        ui_end_frame();
        uint8_t k = ui_wait_key();
        if (k == sk_Enter || k == sk_Graph)
            return true;
        if (k == sk_Yequ || k == sk_Clear)
            return false;
    }
}

static void done_screen(const char *name)
{
    char line[48];
    ui_begin_frame();
    ui_header("All set");
    ui_text_scale(2);
    ui_text_center(UI_BODY_Y + 30, "You're ready!", C_ACCENT);
    ui_text_scale(1);
    snprintf(line, sizeof line, "\"%s\" is set up.", name);
    ui_text_center(UI_BODY_Y + 70, line, C_TEXT);
    ui_text_center(UI_BODY_Y + 90, "Pick New Chat and ask anything.", C_MUTED);
    ui_softkeys("", "", "", "", "Done");
    ui_end_frame();
    ui_wait_key();
}

/* Name -> register. The ESP32's enrollment key is all it normally takes;
 * without it, the owner's setup PIN. A taken name asks for another one. */
bool setup_register(char *name, uint16_t cap, bool ask_name)
{
    char pin[CC_SETUP_PIN_LEN + 1];
    char msg[64];
    pair_info_t p;

    for (;;) {
        if (ask_name) {
            if (!ui_prompt_text("Setup  2 of 2: Name",
                                "What should this calculator be called? "
                                "(Every calculator on the server needs its own name.)",
                                name, cap, false))
                return false;
            if (!name[0])
                continue;
        }
        ask_name = true;

        bool key = pair_info(&p) && (p.flags & CC_PAIR_FLAG_KEY);
        bool ok = false;
        if (key) {
            ui_busy("Setting up with the server...");
            ok = pair_register(name, "", msg, sizeof msg);
        } else {
            /* Fallback: the owner's setup PIN. */
            pin[0] = '\0';
            if (!ui_prompt_text_ex("Setup PIN",
                                   "This ESP32 needs the 8-digit setup PIN from "
                                   "the person who runs your CalcChat server.",
                                   pin, sizeof pin, false, INPUT_NUM))
                return false;
            if (strlen(pin) != CC_SETUP_PIN_LEN) {
                ui_message("Setup PIN", "The PIN has 8 digits.");
                ask_name = false;
                continue;
            }
            ui_busy("Setting up with the server...");
            ok = pair_register(name, pin, msg, sizeof msg);
            memset(pin, 0, sizeof pin);
        }
        if (ok)
            return true;

        pair_info(&p);
        if (p.flags & CC_PAIR_FLAG_BLOCKED) {
            ui_message("Blocked", msg[0] ? msg : "The server owner blocked this calculator.");
            return false;
        }
        ui_message(p.flags & CC_PAIR_FLAG_NAME_TAKEN ? "Name taken" : "Setup",
                   msg[0] ? msg : "Setup failed. Try again.");
        /* name taken: ask for another; other errors: let them retry/edit */
    }
}

bool scr_setup(bool first_run)
{
    static char name[CC_MAX_TITLE + 1] = "My CE";

    if (first_run && !welcome())
        return false;

    /* Step 1: Wi-Fi. */
    step_frame(1, "Wi-Fi");
    ui_text_center(UI_BODY_Y + 50, "Pick your network next.", C_MUTED);
    ui_end_frame();
    if (!net_setup_wifi())
        return false;

    /* Step 2: name, then the ESP32 registers itself. */
    if (!setup_register(name, sizeof name, true))
        return false;
    done_screen(name);
    return true;
}

/* The server owner removed (or blocked) this calculator. Rejoin keeps
 * Wi-Fi and asks only to confirm the name. */
void scr_rejoin(void)
{
    pair_info_t p;
    char name[CC_MAX_TITLE + 1];

    if (!pair_info(&p))
        return;
    strcpy(name, p.name[0] ? p.name : "My CE");
    for (;;) {
        bool blocked = p.flags & CC_PAIR_FLAG_BLOCKED;
        ui_begin_frame();
        ui_header(blocked ? "Blocked" : "Removed from the server");
        ui_text_scale(2);
        ui_text_center(UI_BODY_Y + 24, blocked ? "Blocked" : "Rejoin?", blocked ? C_ERROR : C_ACCENT);
        ui_text_scale(1);
        ui_wrap(UI_MARGIN + 8, UI_BODY_Y + 58, UI_COLS - 2, 4,
                blocked ? "The owner of this CalcChat server blocked this calculator. "
                          "Ask them to unblock it, then try Rejoin."
                        : "The owner of this CalcChat server removed this calculator. "
                          "Rejoin to use it again: it keeps its Wi-Fi and asks for its name.",
                C_TEXT);
        ui_softkeys("Later", "", "", "", "Rejoin");
        ui_end_frame();

        uint8_t k = ui_wait_key();
        if (k == sk_Yequ || k == sk_Clear)
            return;
        if (k == sk_Graph || k == sk_Enter) {
            if (setup_register(name, sizeof name, true)) {
                done_screen(name);
                return;
            }
            if (!pair_info(&p))
                return;
        }
    }
}
