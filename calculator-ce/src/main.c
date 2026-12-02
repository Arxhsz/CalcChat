/*
 * CalcChat for the TI-84 Plus CE.
 * Copyright (c) 2026 Arxhsz. MIT License.
 */
#include "app.h"
#include "link.h"
#include "screens.h"
#include "ui.h"

int main(void)
{
    app_load_config();
    ui_init(g_cfg.theme);

    if (scr_startup()) {
        /* First run (or after a factory reset): set up before the menu. */
        if (g_link.up && !pair_is_done())
            scr_setup(true);
        scr_menu();
    }

    /* Let the ESP32 save state and go back to deep sleep. */
    if (g_link.up) {
        link_reply_t r;
        link_request(CC_SLEEP, NULL, 0, &r);
    }
    link_close();

    ui_end();
    app_save_config();
    return 0;
}
