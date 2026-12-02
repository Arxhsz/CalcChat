/*
 * CalcChat for the TI-84 Plus SE / Silver Edition (monochrome).
 * Copyright (c) 2026 Arxhsz. MIT License.
 *
 * Flash application. Talks protocol v1 (docs/protocol.md) to the ESP32
 * over the 2.5 mm link port; see tilink.h for the byte handshake.
 */
#include <string.h>
#include "link.h"
#include "os.h"
#include "screens.h"
#include "tilink.h"

bool g_quit;

int main(void)
{
    cpu_6mhz();
    os_runindicoff();
    tl_release();
    memset(&g_link, 0, sizeof g_link);

    if (scr_startup()) {
        if (scr_needs_setup())
            scr_setup(true);
        scr_menu();
    }

    /* Let the ESP32 go back to sleep. */
    if (g_link.up) {
        link_reply_t r;
        link_request(CC_SLEEP, 0, 0, &r);
    }
    tl_release();
    memset(PROMPT_RAM, ' ', 128);    /* textShadow: clean home screen */
    memset(PLOT_BUF, 0, 768);        /* leave the graph screen blank */
    return 0;
}
