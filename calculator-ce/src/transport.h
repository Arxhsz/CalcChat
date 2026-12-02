#ifndef CC_TRANSPORT_H
#define CC_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Byte transport underneath the CalcChat protocol. The link layer owns
 * framing, retries and timeouts; a transport only moves bytes.
 */
typedef struct {
    const char *name;
    bool (*open)(void);
    void (*close)(void);
    void (*wake)(void);                           /* nudge a sleeping ESP32 */
    bool (*write)(const uint8_t *data, size_t len);
    int  (*read)(void);                           /* -1 when nothing waiting */
} transport_t;

extern const transport_t transport_uart;
extern const transport_t transport_demo;

#endif
