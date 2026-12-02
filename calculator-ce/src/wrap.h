#ifndef CC_WRAP_H
#define CC_WRAP_H

#include <stdint.h>

/*
 * Find the next display line in s[0..n).
 * Returns the number of characters to draw; *advance is how far to move
 * (it also skips the space or newline the line was broken at).
 * Breaks at newlines, then at the last space, then hard-breaks long words.
 */
uint16_t wrap_next(const char *s, uint16_t n, uint16_t width, uint16_t *advance);

#endif
