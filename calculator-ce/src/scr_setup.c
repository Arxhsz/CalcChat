/*
 * First-run setup, entirely on the calculator:
 *   Welcome -> Wi-Fi -> name this calculator -> setup PIN -> done.
 * The ESP32 registers itself with the gateway using the name and the
 * owner's 8-digit setup PIN (shown on the dashboard). No website, no URL.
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
    snprintf(h, sizeof h, "Setup  %u of 3", step);
    ui_header(h);
    gfx_SetTextScale(2, 2);
    ui_text_center(UI_BODY_Y + 14, title, C_TEXT);
    gfx_SetTextScale(1, 1);
}

static bool welcome(void)
{
    for (;;) {
        ui_begin_frame();
        ui_header("Welcome");
        gfx_SetTextScale(3, 3);
        int x = (UI_W - 8 * 24) / 2;
        ui_text(x, UI_BODY_Y + 22, "Calc", C_TEXT);
        ui_text(x + 96, UI_BODY_Y + 22, "Chat", C_ACCENT);
        gfx_SetTextScale(1, 1);
        ui_text_center(UI_BODY_Y + 60, "Let's get you set up.", C_TEXT);
        ui_text_center(UI_BODY_Y + 80, "1. Connect to Wi-Fi", C_MUTED);
        ui_text_center(UI_BODY_Y + 92, "2. Name this calculator", C_MUTED);
        ui_text_center(UI_BODY_Y + 104, "3. Enter the setup PIN", C_MUTED);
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
    gfx_SetTextScale(2, 2);
    ui_text_center(UI_BODY_Y + 30, "You're ready!", C_ACCENT);
    gfx_SetTextScale(1, 1);
    snprintf(line, sizeof line, "\"%s\" is set up.", name);
    ui_text_center(UI_BODY_Y + 70, line, C_TEXT);
    ui_text_center(UI_BODY_Y + 90, "Pick New Chat and ask anything.", C_MUTED);
    ui_softkeys("", "", "", "", "Done");
    ui_end_frame();
    ui_wait_key();
}

bool scr_setup(bool first_run)
{
    static char name[CC_MAX_TITLE + 1] = "My CE";
    char pin[CC_SETUP_PIN_LEN + 1];
    char msg[64];

    if (first_run && !welcome())
        return false;

    /* Step 1: Wi-Fi. */
    step_frame(1, "Wi-Fi");
    ui_text_center(UI_BODY_Y + 50, "Pick your network next.", C_MUTED);
    ui_end_frame();
    if (!net_setup_wifi())
        return false;

    /* Step 2: name. */
    for (;;) {
        if (!ui_prompt_text("Setup  2 of 3: Name",
                            "What should this calculator be called? "
                            "(You'll see it on the server dashboard.)",
                            name, sizeof name, false))
            return false;
        if (name[0])
            break;
    }

    /* Step 3: setup PIN, until it works or the user stops. */
    for (;;) {
        pin[0] = '\0';
        if (!ui_prompt_text_ex("Setup  3 of 3: PIN",
                               "Enter the 8-digit setup PIN from the person "
                               "who runs your CalcChat server.",
                               pin, sizeof pin, false, INPUT_NUM))
            return false;
        if (strlen(pin) != CC_SETUP_PIN_LEN) {
            ui_message("Setup PIN", "The PIN has 8 digits.");
            continue;
        }
        ui_busy("Setting up with the server...");
        bool ok = pair_register(name, pin, msg, sizeof msg);
        memset(pin, 0, sizeof pin);
        if (ok)
            break;
        ui_message("Setup", msg[0] ? msg : "Setup failed. Try again.");
    }

    done_screen(name);
    return true;
}
