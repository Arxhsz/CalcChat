/* TI-83 Plus family OS calls and hardware used by CalcChat SE. */
#ifndef SE_OS_H
#define SE_OS_H

#include <stdint.h>
#include <stdbool.h>

/* RAM the app borrows while it runs (TI-83 Plus memory map). */
#define PLOT_BUF   ((uint8_t *)0x9340)  /* plotSScreen, 768 B: our screen  */
#define FRAME_RAM  ((void *)0x86EC)     /* saveSScreen, 768 B: link frame  */
#define TEXT_RAM   ((char *)0x9872)     /* appBackUpScreen, 768 B: chat    */
#define TEXT_RAM_SIZE 760u
#define PROMPT_RAM ((char *)0x8508)     /* textShadow, 128 B: typed text   */

/* _GetCSC scan codes (same on every TI-83 Plus / 84 Plus model). */
enum {
    K_DOWN = 0x01, K_LEFT = 0x02, K_RIGHT = 0x03, K_UP = 0x04, K_ENTER = 0x09,
    K_ADD = 0x0A, K_SUB = 0x0B, K_MUL = 0x0C, K_DIV = 0x0D, K_POWER = 0x0E,
    K_CLEAR = 0x0F, K_CHS = 0x11, K_3 = 0x12, K_6 = 0x13, K_9 = 0x14,
    K_RPAREN = 0x15, K_TAN = 0x16, K_VARS = 0x17, K_DECPNT = 0x19, K_2 = 0x1A,
    K_5 = 0x1B, K_8 = 0x1C, K_LPAREN = 0x1D, K_COS = 0x1E, K_PRGM = 0x1F,
    K_STAT = 0x20, K_0 = 0x21, K_1 = 0x22, K_4 = 0x23, K_7 = 0x24,
    K_COMMA = 0x25, K_SIN = 0x26, K_APPS = 0x27, K_XTON = 0x28, K_STORE = 0x2A,
    K_LN = 0x2B, K_LOG = 0x2C, K_SQUARE = 0x2D, K_RECIP = 0x2E, K_MATH = 0x2F,
    K_ALPHA = 0x30, K_GRAPH = 0x31, K_TRACE = 0x32, K_ZOOM = 0x33,
    K_WINDOW = 0x34, K_YEQU = 0x35, K_2ND = 0x36, K_MODE = 0x37, K_DEL = 0x38
};

uint8_t os_getcsc(void);      /* bcall(_GetCSC): 0 if no key */
void    os_grbufcpy(void);    /* bcall(_GrBufCpy): plotSScreen -> LCD */
void    os_runindicoff(void); /* bcall(_RunIndicOff) */
void    cpu_6mhz(void);       /* fixed speed: our delays assume 6 MHz */
void    delay_ms(uint16_t ms);

/* Wait for a key, calling idle() about every 50 ms (heartbeat). */
uint8_t wait_key(void (*idle)(void));

#endif
