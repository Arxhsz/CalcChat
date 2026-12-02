#include "os.h"

/* bcall = RST 28h followed by the routine address (TI-83 Plus SDK). */
uint8_t os_getcsc(void) __naked
{
    __asm
        push    ix
        rst     0x28
        .dw     0x4018          ; _GetCSC -> A
        pop     ix
        ret
    __endasm;
}

void os_grbufcpy(void) __naked
{
    __asm
        push    ix
        rst     0x28
        .dw     0x486A          ; _GrBufCpy
        pop     ix
        ret
    __endasm;
}

void os_runindicoff(void) __naked
{
    __asm
        push    ix
        rst     0x28
        .dw     0x4570          ; _RunIndicOff
        pop     ix
        ret
    __endasm;
}

__sfr __at 0x20 cpu_speed_port;

void cpu_6mhz(void)
{
    cpu_speed_port = 0;         /* 83+ SE / 84+: 0 = 6 MHz */
}

/* ~1 ms at 6 MHz: 230 x 26 T-states. */
void delay_ms(uint16_t ms) __naked
{
    (void)ms;
    __asm
        ; sdcccall(1): ms in HL
    70001$:
        ld      a, h
        or      a, l
        ret     z
        ld      bc, #230
    70002$:
        dec     bc
        ld      a, b
        or      a, c
        jr      nz, 70002$
        dec     hl
        jr      70001$
    __endasm;
}

uint8_t wait_key(void (*idle)(void))
{
    uint8_t k, n = 0;
    for (;;) {
        k = os_getcsc();
        if (k)
            return k;
        delay_ms(5);
        if (++n >= 10) {
            n = 0;
            if (idle)
                idle();
        }
    }
}
