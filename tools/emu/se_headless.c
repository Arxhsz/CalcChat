/*
 * se-headless: a TI-84 Plus Silver Edition, emulated by TilEm's core, driven
 * over stdin with the same commands as the patched cemu-headless:
 *
 *   run <ms>              run as fast as possible
 *   run-realtime <ms>     run at real speed (the link to the ESP32 needs it)
 *   key <name> [hold-ms]  press and release a key (names as cemu-headless)
 *   screenshot <bmp>      96x64 LCD, scaled 4x, 24-bit BMP
 *   quit
 *
 * Each command answers one line starting with OK (or ERR). It prints
 * TILEM_HEADLESS_READY first.
 *
 * The link port (2.5 mm jack) is wired to CALCCHAT_LINK_PORT (the virtual
 * ESP32's pty) through TilEm's GrayLink emulation, which speaks the TI
 * link bit protocol (tip/ring handshake, LSB first): the same protocol as
 * the SE app's tilink.c and the ESP32's TiLinkStream.
 *
 * Build: tools/emu/build_se.sh (needs the TilEm sources in ~/CE-UART/tilem).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "tilem.h"
#include "scancodes.h"

/* ---- host functions TilEm needs ------------------------------------- */

void *tilem_malloc(size_t s) { void *p = malloc(s ? s : 1); if (!p) abort(); return p; }
void *tilem_malloc0(size_t s) { void *p = calloc(1, s ? s : 1); if (!p) abort(); return p; }
void *tilem_malloc_atomic(size_t s) { return tilem_malloc(s); }
void *tilem_try_malloc(size_t s) { return malloc(s ? s : 1); }
void *tilem_try_malloc0(size_t s) { return calloc(1, s ? s : 1); }
void *tilem_try_malloc_atomic(size_t s) { return malloc(s ? s : 1); }
void *tilem_realloc(void *p, size_t s) { p = realloc(p, s ? s : 1); if (!p) abort(); return p; }
void tilem_free(void *p) { free(p); }
const char *tilem_gettext(const char *m) { return m; }

static void vmsg(const char *kind, const char *msg, va_list ap)
{
    fprintf(stderr, "tilem %s: ", kind);
    vfprintf(stderr, msg, ap);
    fputc('\n', stderr);
}
void tilem_message(TilemCalc *c, const char *m, ...) { va_list a; (void)c; va_start(a, m); vmsg("msg", m, a); va_end(a); }
void tilem_warning(TilemCalc *c, const char *m, ...) { va_list a; (void)c; va_start(a, m); vmsg("warning", m, a); va_end(a); }
void tilem_internal(TilemCalc *c, const char *m, ...) { va_list a; (void)c; va_start(a, m); vmsg("internal", m, a); va_end(a); }

/* ---- keys ----------------------------------------------------------- */

static const struct { const char *name; int code; } keys[] = {
    {"graph", TILEM_KEY_GRAPH}, {"trace", TILEM_KEY_TRACE}, {"zoom", TILEM_KEY_ZOOM},
    {"window", TILEM_KEY_WINDOW}, {"wind", TILEM_KEY_WINDOW}, {"yequ", TILEM_KEY_YEQU},
    {"y=", TILEM_KEY_YEQU}, {"2nd", TILEM_KEY_2ND}, {"mode", TILEM_KEY_MODE}, {"del", TILEM_KEY_DEL},
    {"on", TILEM_KEY_ON}, {"sto", TILEM_KEY_STORE}, {"ln", TILEM_KEY_LN}, {"log", TILEM_KEY_LOG},
    {"sq", TILEM_KEY_SQUARE}, {"inv", TILEM_KEY_RECIP}, {"math", TILEM_KEY_MATH},
    {"alpha", TILEM_KEY_ALPHA}, {"0", TILEM_KEY_0}, {"1", TILEM_KEY_1}, {"4", TILEM_KEY_4},
    {"7", TILEM_KEY_7}, {"comma", TILEM_KEY_COMMA}, {"sin", TILEM_KEY_SIN},
    {"apps", TILEM_KEY_MATRIX}, {"xton", TILEM_KEY_GRAPHVAR}, {"xtn", TILEM_KEY_GRAPHVAR},
    {"dot", TILEM_KEY_DECPNT}, {"2", TILEM_KEY_2}, {"5", TILEM_KEY_5}, {"8", TILEM_KEY_8},
    {"lpar", TILEM_KEY_LPAREN}, {"cos", TILEM_KEY_COS}, {"prgm", TILEM_KEY_PRGM},
    {"stat", TILEM_KEY_STAT}, {"neg", TILEM_KEY_CHS}, {"3", TILEM_KEY_3}, {"6", TILEM_KEY_6},
    {"9", TILEM_KEY_9}, {"rpar", TILEM_KEY_RPAREN}, {"tan", TILEM_KEY_TAN}, {"vars", TILEM_KEY_VARS},
    {"enter", TILEM_KEY_ENTER}, {"add", TILEM_KEY_ADD}, {"sub", TILEM_KEY_SUB},
    {"mul", TILEM_KEY_MUL}, {"div", TILEM_KEY_DIV}, {"pow", TILEM_KEY_POWER},
    {"clear", TILEM_KEY_CLEAR}, {"clr", TILEM_KEY_CLEAR}, {"down", TILEM_KEY_DOWN},
    {"left", TILEM_KEY_LEFT}, {"right", TILEM_KEY_RIGHT}, {"up", TILEM_KEY_UP},
};

static int key_code(const char *n)
{
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(keys[i].name, n))
            return keys[i].code;
    return -1;
}

/* ---- link cable to the virtual ESP32 -------------------------------- */

static TilemCalc *calc;
static int link_fd = -1;
static int cable_in = -1;          /* byte waiting to go to the calculator */
static unsigned long bytes_in, bytes_out;
static unsigned long long emu_us;      /* emulated time */

static void link_open(void)
{
    const char *p = getenv("CALCCHAT_LINK_PORT");
    if (!p || !*p)
        return;
    link_fd = open(p, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (link_fd < 0) {
        fprintf(stderr, "link: cannot open %s: %s\n", p, strerror(errno));
        return;
    }
    struct termios t;
    if (tcgetattr(link_fd, &t) == 0) {
        cfmakeraw(&t);
        tcsetattr(link_fd, TCSANOW, &t);
    }
    calc->linkport.linkemu = TILEM_LINK_EMULATOR_GRAY;
    tilem_linkport_graylink_reset(calc);
}

/* Like the ESP32's TiLinkStream: a byte whose next bit doesn't come within
 * 30 ms is dropped. (The SE app's wake pulse pulls tip low for 50 ms: one
 * lone "0" bit that must not shift every byte after it.) */
static unsigned partial_bits, partial_us;

static void link_timeout(unsigned us)
{
    unsigned bits = calc->linkport.graylinkinbits;
    if (bits && bits < 8 && bits == partial_bits && !calc->linkport.graylinkoutbits) {
        partial_us += us;
        if (partial_us > 30000) {
            calc->linkport.graylinkinbits = 0;
            calc->linkport.graylinkin = 0;
            partial_us = 0;
        }
    } else {
        partial_us = 0;
    }
    partial_bits = bits;
}

/* Before each byte to the calculator, its lines must have been idle for a
 * moment (as with a real ESP32, which needs time to answer): otherwise the
 * calculator, still checking that its own last bit was released, sees the
 * next byte's first bit instead and gives up. */
static unsigned idle_us;

static void link_pump(void)
{
    if (link_fd < 0)
        return;
    if (cable_in < 0) {
        unsigned char b;
        if (read(link_fd, &b, 1) == 1)
            cable_in = b;
    }
    if (cable_in >= 0 && idle_us >= 500 && tilem_linkport_graylink_send_byte(calc, (byte)cable_in) == 0) {
        if (getenv("CALCCHAT_LINK_TRACE"))
            fprintf(stderr, "esp>calc %02x t=%llu\n", cable_in, emu_us / 1000);
        cable_in = -1;
        bytes_in++;
    }
    int out = tilem_linkport_graylink_get_byte(calc);
    if (out >= 0) {
        unsigned char b = (unsigned char)out;
        if (getenv("CALCCHAT_LINK_TRACE"))
            fprintf(stderr, "calc>esp %02x t=%llu\n", b, emu_us / 1000);
        if (write(link_fd, &b, 1) == 1)
            bytes_out++;
    }
}

/* Run in short slices so the cable keeps up with the calculator. */
static void run_ms(unsigned ms, int realtime)
{
    const int slice_us = 250;
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (unsigned long us = 0; us < ms * 1000UL; us += slice_us) {
        link_pump();
        tilem_z80_run_time(calc, slice_us, NULL);
        emu_us += slice_us;
        link_pump();
        if (link_fd >= 0) {
            link_timeout(slice_us);
            idle_us = (calc->linkport.lines & 3) || calc->linkport.graylinkoutbits ||
                      calc->linkport.graylinkinbits ? 0 : idle_us + slice_us;
        }
        if (realtime) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long el = (now.tv_sec - t0.tv_sec) * 1000000L + (now.tv_nsec - t0.tv_nsec) / 1000;
            if ((long)us > el) {
                struct timespec d = { 0, ((long)us - el) * 1000L };
                nanosleep(&d, NULL);
            }
        }
    }
}

/* ---- screenshot ----------------------------------------------------- */

static int screenshot(const char *path)
{
    const int S = 4;
    TilemLCDBuffer *lcd = tilem_lcd_buffer_new();
    tilem_lcd_get_frame1(calc, lcd);
    int w = lcd->width * S, h = lcd->height * S, row = (w * 3 + 3) & ~3;
    FILE *f = fopen(path, "wb");
    if (!f) {
        tilem_lcd_buffer_free(lcd);
        return -1;
    }
    unsigned char hdr[54] = { 'B', 'M' };
    unsigned size = 54 + row * h;
    #define P32(o, v) do { hdr[o] = (v) & 255; hdr[o+1] = ((v) >> 8) & 255; hdr[o+2] = ((v) >> 16) & 255; hdr[o+3] = ((v) >> 24) & 255; } while (0)
    P32(2, size); P32(10, 54); P32(14, 40); P32(18, w); P32(22, h);
    hdr[26] = 1; hdr[28] = 24; P32(34, row * h);
    fwrite(hdr, 1, 54, f);
    unsigned char *line = calloc(1, row);
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            int on = lcd->data[(y / S) * lcd->rowstride + x / S];
            /* gray-green LCD, dark pixels */
            unsigned char r = on ? 0x1e : 0xb7, g = on ? 0x26 : 0xc4, b = on ? 0x1e : 0xa6;
            line[x * 3] = b; line[x * 3 + 1] = g; line[x * 3 + 2] = r;
        }
        fwrite(line, 1, row, f);
    }
    free(line);
    fclose(f);
    tilem_lcd_buffer_free(lcd);
    return 0;
}

/* ---- main ----------------------------------------------------------- */

int main(int argc, char **argv)
{
    const char *rom = NULL;
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--rom"))
            rom = argv[++i];
    if (!rom) {
        fprintf(stderr, "usage: se-headless --rom ti84se.rom\n");
        return 2;
    }
    FILE *rf = fopen(rom, "rb");
    if (!rf) {
        perror(rom);
        return 2;
    }
    calc = tilem_calc_new(TILEM_CALC_TI84P_SE);
    if (!calc || tilem_calc_load_state(calc, rf, NULL)) {
        fprintf(stderr, "could not load %s\n", rom);
        return 2;
    }
    fclose(rf);
    tilem_calc_reset(calc);
    link_open();

    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("TILEM_HEADLESS_READY\n");

    char line[1024];
    while (fgets(line, sizeof line, stdin)) {
        char cmd[32] = "", a1[900] = "", a2[64] = "";
        if (sscanf(line, "%31s %899s %63s", cmd, a1, a2) < 1)
            continue;
        if (!strcmp(cmd, "quit") || !strcmp(cmd, "exit")) {
            printf("OK quit\n");
            break;
        } else if (!strcmp(cmd, "run") || !strcmp(cmd, "run-realtime")) {
            run_ms((unsigned)atoi(a1), cmd[3] == '-');
            printf("OK %s %s\n", cmd, a1);
        } else if (!strcmp(cmd, "key")) {
            int k = key_code(a1);
            if (k < 0) {
                printf("ERR unknown key %s\n", a1);
                continue;
            }
            unsigned hold = a2[0] ? (unsigned)atoi(a2) : 80;
            tilem_keypad_press_key(calc, k);
            run_ms(hold, 1);
            tilem_keypad_release_key(calc, k);
            printf("OK key %s\n", a1);
        } else if (!strcmp(cmd, "screenshot")) {
            printf(screenshot(a1) ? "ERR failed to write %s\n" : "OK screenshot %s\n", a1);
        } else if (!strcmp(cmd, "status")) {
            printf("OK status link_in=%lu link_out=%lu outbits=%u inbits=%u lines=%u\n", bytes_in, bytes_out,
                   (unsigned)calc->linkport.graylinkoutbits, (unsigned)calc->linkport.graylinkinbits,
                   (unsigned)calc->linkport.lines);
        } else {
            printf("ERR unknown command %s\n", cmd);
        }
    }
    tilem_calc_free(calc);
    return 0;
}
