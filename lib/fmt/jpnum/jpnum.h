/* lib/fmt/jpnum/jpnum.h: the RFC 8259 number grammar as a byte-driven state machine (split from jpull via jlex, L071).
 * Level L3. Deps: none (std only). Reuse: jlex.
 *
 * Grammar: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?  (no leading '+', no leading zeros, no bare '.').
 * The state is one small value the caller keeps; the module has no memory of its own. Begin with jpnum_start on the
 * first byte (which must be '-' or a digit), then feed each following byte to jpnum_next:
 *  - JPNUM_BAD: the byte is an error (the number is malformed with it);
 *  - JPNUM_END: the number is complete WITHOUT this byte (it belongs to what follows);
 *  - any other state: the byte belongs to the number. A number is complete at the end of the input iff
 *    jpnum_complete(state) (i.e. it does not stop after '-', '.', 'e', 'E' or an exponent sign).
 * JPNUM_END and JPNUM_BAD are results only; they are never fed back to jpnum_next. */
#ifndef LIB_FMT_JPNUM_JPNUM_H
#define LIB_FMT_JPNUM_JPNUM_H

#include <stdbool.h>

/* The states from JPNUM_ZERO to JPNUM_EXP are complete numbers. */
typedef enum {
    JPNUM_SIGN,  /* after '-' */
    JPNUM_FRAC0, /* after '.' */
    JPNUM_EXP0,  /* after 'e' or 'E' */
    JPNUM_EXPS,  /* after the exponent sign */
    JPNUM_ZERO,  /* the integer part is "0" (or "-0") */
    JPNUM_INT,   /* the integer part is 1-9 followed by digits */
    JPNUM_FRAC,  /* digits after '.' */
    JPNUM_EXP,   /* digits after the exponent */
    JPNUM_END,
    JPNUM_BAD
} jpnum_t;

jpnum_t jpnum_start(unsigned char first);           /* '-' -> JPNUM_SIGN, '0' -> JPNUM_ZERO, else JPNUM_INT */
jpnum_t jpnum_next(jpnum_t state, unsigned char c);  /* state must be JPNUM_SIGN..JPNUM_EXP */
bool jpnum_complete(jpnum_t state);                 /* true for JPNUM_ZERO..JPNUM_EXP */

#endif
