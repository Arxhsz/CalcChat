#ifndef CC_PAYLOAD_H
#define CC_PAYLOAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounds-checked payload writer. Writes past cap set overflow and are dropped. */
typedef struct {
    uint8_t *buf;
    uint16_t len;
    uint16_t cap;
    bool     overflow;
} pw_t;

void pw_init(pw_t *w, uint8_t *buf, uint16_t cap);
void pw_u8(pw_t *w, uint8_t v);
void pw_u16(pw_t *w, uint16_t v);
void pw_u32(pw_t *w, uint32_t v);
void pw_bytes(pw_t *w, const void *data, uint16_t n);
void pw_str(pw_t *w, const char *s);   /* NUL-terminated          */
void pw_lstr(pw_t *w, const char *s);  /* u8 length + bytes (<=255) */
void pw_text(pw_t *w, const char *s);  /* bytes, no terminator    */

/* Bounds-checked payload reader. Reads past the end set err and return 0. */
typedef struct {
    const uint8_t *buf;
    uint16_t len;
    uint16_t pos;
    bool     err;
} pr_t;

void     pr_init(pr_t *r, const uint8_t *buf, uint16_t len);
uint8_t  pr_u8(pr_t *r);
int8_t   pr_i8(pr_t *r);
uint16_t pr_u16(pr_t *r);
uint32_t pr_u32(pr_t *r);
/* Copy a NUL-terminated string, truncating to cap-1. */
void     pr_str(pr_t *r, char *dst, uint16_t cap);
/* Copy a u8-length string, truncating to cap-1. */
void     pr_lstr(pr_t *r, char *dst, uint16_t cap);
/* Remaining bytes. */
const uint8_t *pr_rest(pr_t *r, uint16_t *n);

#ifdef __cplusplus
}
#endif

#endif
