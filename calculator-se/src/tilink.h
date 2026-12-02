/*
 * TI link port (2.5 mm jack) byte transport to the ESP32.
 * Two open-drain lines, tip and ring, both pulled up inside the calculator.
 * A byte is 8 bits, LSB first, each with a handshake:
 *   bit 0: sender pulls TIP low;  receiver acks by pulling RING low;
 *          sender releases TIP;   receiver releases RING.
 *   bit 1: same with RING and TIP swapped.
 * Port 00h: writing 1 to bit 0/1 pulls tip/ring low; reading bit 0/1 gives
 * the line level (1 = high).
 * The ESP32 (firmware/src/protocol/tilink.cpp) implements the other side.
 */
#ifndef SE_TILINK_H
#define SE_TILINK_H

#include <stdint.h>
#include <stdbool.h>

bool tl_send(uint8_t b);                /* false on timeout */
int  tl_recv(uint16_t wait_ms);         /* byte, or -1 if nothing arrives */
void tl_release(void);
void tl_wake(void);                     /* hold TIP low 50 ms */

#endif
