#ifndef CC_INPUT_H
#define CC_INPUT_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Text entry with calculator keys.
 *   [alpha]        cycle mode: abc -> ABC -> 123
 *   [X,T,theta,n]  space (any mode); [0] is also space in letter modes
 *   [<] [>]        move cursor
 *   [del]          delete before cursor
 *   [clear]        clear field (on an empty field: cancel)
 *   [enter]        submit
 * Letters follow the green ALPHA legends printed on the keypad.
 */

enum input_mode {
    INPUT_LOWER = 0,
    INPUT_UPPER = 1,
    INPUT_NUM   = 2
};

enum input_result {
    INPUT_NONE = 0,
    INPUT_CHANGED,
    INPUT_SUBMIT,
    INPUT_CANCEL,
    INPUT_UNHANDLED
};

typedef struct {
    char    *buf;
    uint16_t cap;     /* includes the terminator */
    uint16_t len;
    uint16_t cursor;
    uint8_t  mode;
    bool     masked;
} textfield_t;

void        tf_init(textfield_t *tf, char *buf, uint16_t cap);
void        tf_set(textfield_t *tf, const char *s);
void        tf_clear(textfield_t *tf);
uint8_t     tf_key(textfield_t *tf, uint8_t key);
const char *tf_mode_label(const textfield_t *tf);

/* Draw a wrapped field in a box. Keeps the cursor line visible. */
void        tf_draw(const textfield_t *tf, int x, int y, uint8_t cols,
                    uint8_t rows, bool focused);

#endif
