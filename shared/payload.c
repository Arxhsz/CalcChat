#include <string.h>
#include "payload.h"

void pw_init(pw_t *w, uint8_t *buf, uint16_t cap)
{
    w->buf = buf;
    w->len = 0;
    w->cap = cap;
    w->overflow = false;
}

void pw_u8(pw_t *w, uint8_t v)
{
    if (w->len >= w->cap) {
        w->overflow = true;
        return;
    }
    w->buf[w->len++] = v;
}

void pw_u16(pw_t *w, uint16_t v)
{
    pw_u8(w, (uint8_t)(v & 0xFF));
    pw_u8(w, (uint8_t)(v >> 8));
}

void pw_u32(pw_t *w, uint32_t v)
{
    pw_u16(w, (uint16_t)(v & 0xFFFF));
    pw_u16(w, (uint16_t)(v >> 16));
}

void pw_bytes(pw_t *w, const void *data, uint16_t n)
{
    if ((uint32_t)w->len + n > w->cap) {
        w->overflow = true;
        n = w->cap - w->len;
    }
    memcpy(w->buf + w->len, data, n);
    w->len += n;
}

void pw_str(pw_t *w, const char *s)
{
    pw_bytes(w, s, (uint16_t)strlen(s));
    pw_u8(w, 0);
}

void pw_lstr(pw_t *w, const char *s)
{
    size_t n = strlen(s);
    if (n > 255)
        n = 255;
    pw_u8(w, (uint8_t)n);
    pw_bytes(w, s, (uint16_t)n);
}

void pw_text(pw_t *w, const char *s)
{
    pw_bytes(w, s, (uint16_t)strlen(s));
}

void pr_init(pr_t *r, const uint8_t *buf, uint16_t len)
{
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->err = false;
}

uint8_t pr_u8(pr_t *r)
{
    if (r->pos >= r->len) {
        r->err = true;
        return 0;
    }
    return r->buf[r->pos++];
}

int8_t pr_i8(pr_t *r)
{
    return (int8_t)pr_u8(r);
}

uint16_t pr_u16(pr_t *r)
{
    uint16_t lo = pr_u8(r);
    uint16_t hi = pr_u8(r);
    return (uint16_t)(lo | (hi << 8));
}

uint32_t pr_u32(pr_t *r)
{
    uint32_t lo = pr_u16(r);
    return lo | ((uint32_t)pr_u16(r) << 16);
}

void pr_str(pr_t *r, char *dst, uint16_t cap)
{
    uint16_t n = 0;

    for (;;) {
        if (r->pos >= r->len) {
            r->err = true;
            break;
        }
        char c = (char)r->buf[r->pos++];
        if (c == '\0')
            break;
        if (n + 1 < cap)
            dst[n++] = c;
    }
    if (cap)
        dst[n] = '\0';
}

void pr_lstr(pr_t *r, char *dst, uint16_t cap)
{
    uint8_t len = pr_u8(r);
    uint16_t n = 0;

    for (uint16_t i = 0; i < len; i++) {
        if (r->pos >= r->len) {
            r->err = true;
            break;
        }
        char c = (char)r->buf[r->pos++];
        if (n + 1 < cap)
            dst[n++] = c;
    }
    if (cap)
        dst[n] = '\0';
}

const uint8_t *pr_rest(pr_t *r, uint16_t *n)
{
    *n = r->len - r->pos;
    const uint8_t *p = r->buf + r->pos;
    r->pos = r->len;
    return p;
}
