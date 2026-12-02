#include "wrap.h"

uint16_t wrap_next(const char *s, uint16_t n, uint16_t width, uint16_t *advance)
{
    uint16_t i = 0;
    uint16_t last_space = 0;
    int have_space = 0;

    if (width == 0)
        width = 1;

    while (i < n && i < width) {
        if (s[i] == '\n') {
            *advance = i + 1;
            return i;
        }
        if (s[i] == ' ') {
            last_space = i;
            have_space = 1;
        }
        i++;
    }

    if (i == n) {
        *advance = n;
        return n;
    }

    /* Line is full and more text follows. */
    if (s[i] == ' ' || s[i] == '\n') {
        *advance = i + 1;
        return i;
    }
    if (have_space && last_space > 0) {
        *advance = last_space + 1;
        return last_space;
    }
    *advance = width;
    return width;
}
