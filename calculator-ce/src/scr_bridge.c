/*
 * USB bridge: the calculator appears to a computer as a USB serial port
 * (CDC ACM, via srldrvce) and relays bytes both ways to the ESP32 on the
 * internal UART. The computer (CalcChat Bridge for Mac, or
 * firmware/tools/calcsim.py) then speaks protocol v1 to the ESP32 directly:
 * status, Wi-Fi, pairing, settings, and firmware uploads.
 *
 * The CE polls its UART (16-byte FIFO, ~1.4 ms at 115200 baud), so the
 * relay loop never draws while bytes are moving. A dropped byte shows up as
 * a CRC error and the host retries; the ESP32 replays its cached reply.
 *
 * tice/OS calls are not allowed between usb_Init and usb_Cleanup, so keys
 * are read with keypadc here, not os_GetCSC.
 */
#include <graphx.h>
#include <keypadc.h>
#include <srldrvce.h>
#include <stdio.h>
#include <string.h>
#include <sys/timers.h>
#include <usbdrvce.h>
#include "app.h"
#include "screens.h"
#include "transport.h"
#include "uart.h"
#include "ui.h"

static srl_device_t srl;
static uint8_t srl_buf[512];
static bool host_ready;      /* host configured us; open in the main loop */
static bool srl_open;

/* UART -> USB bytes that srl_Write could not take yet. */
static uint8_t pend[1024];
static uint16_t pend_head, pend_len;

static uint32_t to_esp, to_host, dropped;

static usb_error_t on_usb(usb_event_t event, void *event_data,
                          usb_callback_data_t *data)
{
    usb_error_t err = srl_UsbEventCallback(event, event_data, data);
    if (err != USB_SUCCESS)
        return err;
    if (event == USB_HOST_CONFIGURE_EVENT)
        host_ready = true;
    if (event == USB_DEVICE_DISCONNECTED_EVENT && srl_open && event_data == srl.dev) {
        srl_Close(&srl);
        srl_open = false;
        host_ready = false;
    }
    return USB_SUCCESS;
}

static void draw(const char *status, uint8_t color)
{
    char line[48];

    ui_begin_frame();
    ui_header("USB Bridge");
    int y = UI_BODY_Y + 8;
    ui_text(UI_MARGIN, y, "Connect this calculator's USB port to", C_MUTED);
    ui_text(UI_MARGIN, y + 12, "your Mac and open CalcChat Bridge.", C_MUTED);
    ui_text(UI_MARGIN, y + 30, "The Mac then talks straight to the", C_MUTED);
    ui_text(UI_MARGIN, y + 42, "ESP32: status, Wi-Fi, pairing, updates.", C_MUTED);

    ui_text_center(y + 70, status, color);

    snprintf(line, sizeof line, "Mac -> ESP32   %lu bytes", (unsigned long)to_esp);
    ui_text(UI_MARGIN + 30, y + 96, line, C_TEXT);
    snprintf(line, sizeof line, "ESP32 -> Mac   %lu bytes", (unsigned long)to_host);
    ui_text(UI_MARGIN + 30, y + 110, line, C_TEXT);
    if (dropped) {
        snprintf(line, sizeof line, "Overflow       %lu bytes", (unsigned long)dropped);
        ui_text(UI_MARGIN + 30, y + 124, line, C_WARN);
    }
    ui_text(UI_MARGIN, UI_FOOTER_Y - 14, "The chat link is paused meanwhile.", C_MUTED);
    ui_softkeys("Stop", "", "", "", "");
    ui_end_frame();
}

static void flush_pending(void)
{
    while (pend_len && srl_open) {
        uint16_t n = pend_len;
        if (pend_head + n > sizeof pend)
            n = (uint16_t)(sizeof pend - pend_head);
        int w = srl_Write(&srl, pend + pend_head, n);
        if (w <= 0)
            return;
        pend_head = (uint16_t)((pend_head + w) % sizeof pend);
        pend_len -= (uint16_t)w;
        to_host += (uint32_t)w;
    }
}

void scr_bridge(void)
{
    if (g_cfg.link_mode == LINK_MODE_DEMO) {
        ui_message("USB bridge", "The bridge needs the real ESP32. Switch "
                   "Connection to ESP32 UART in Settings first.");
        return;
    }

    /* The bridge owns the UART: stop the app's own link (and heartbeat). */
    link_close();
    uart_set_divisor(g_cfg.uart_divisor);
    if (!transport_uart.open()) {
        ui_message("USB bridge", "The UART did not respond.");
        app_connect();
        return;
    }

    host_ready = srl_open = false;
    pend_head = pend_len = 0;
    to_esp = to_host = dropped = 0;

    draw("Starting USB...", C_MUTED);
    usb_error_t uerr = usb_Init(on_usb, NULL, srl_GetCDCStandardDescriptors(),
                                USB_DEFAULT_INIT_FLAGS);
    if (uerr != USB_SUCCESS) {
        usb_Cleanup();
        transport_uart.close();
        char m[48];
        snprintf(m, sizeof m, "USB could not start (error %u).", (unsigned)uerr);
        ui_message("USB bridge", m);
        app_connect();
        return;
    }

    bool shown_open = false;
    clock_t last_move = clock(), last_draw = 0;
    uint32_t drawn_esp = 1, drawn_host = 1;

    for (;;) {
        usb_HandleEvents();

        if (host_ready && !srl_open) {
            /* srl_Open must not run inside the USB event handler. */
            srl_open = srl_Open(&srl, usb_FindDevice(NULL, NULL, USB_SKIP_HUBS),
                                srl_buf, sizeof srl_buf, SRL_INTERFACE_ANY,
                                115200) == SRL_SUCCESS;
            host_ready = srl_open;
        }

        bool moved = false;

        /* ESP32 -> buffer: drain the 16-byte FIFO first, every pass. */
        for (int b; (b = transport_uart.read()) >= 0;) {
            if (pend_len < sizeof pend) {
                pend[(pend_head + pend_len) % sizeof pend] = (uint8_t)b;
                pend_len++;
            } else {
                dropped++;
            }
            moved = true;
        }
        flush_pending();

        /* Mac -> ESP32. */
        if (srl_open) {
            uint8_t in[64];
            int n = srl_Read(&srl, in, sizeof in);
            if (n > 0) {
                transport_uart.write(in, (size_t)n);
                to_esp += (uint32_t)n;
                moved = true;
            } else if (n < 0) {
                srl_Close(&srl);
                srl_open = false;
            }
        }

        if (moved) {
            last_move = clock();
            continue;
        }

        /* Idle: keys and (rarely) the screen. */
        kb_Scan();
        if (kb_IsDown(kb_KeyClear) || kb_IsDown(kb_KeyYequ))
            break;

        bool changed = srl_open != shown_open || to_esp != drawn_esp || to_host != drawn_host;
        if (changed && TICKS_SINCE(last_move) > MS_TO_TICKS(300) &&
            TICKS_SINCE(last_draw) > MS_TO_TICKS(500)) {
            draw(srl_open ? "Connected to computer" : "Waiting for computer...",
                 srl_open ? C_ACCENT : C_WARN);
            shown_open = srl_open;
            drawn_esp = to_esp;
            drawn_host = to_host;
            last_draw = clock();
        }
    }

    if (srl_open)
        srl_Close(&srl);
    usb_Cleanup();
    transport_uart.close();
    /* Wait for the key to be released so the menu does not see it. */
    do kb_Scan(); while (kb_IsDown(kb_KeyClear) || kb_IsDown(kb_KeyYequ));

    ui_busy("Reconnecting to the ESP32...");
    app_connect();
}
