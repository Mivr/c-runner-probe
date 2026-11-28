/* lib/fmt/jpnum/src/jpnum.c: the number grammar as a transition table; split from jpull via jlex (L071). */
#include "lib/fmt/jpnum/jpnum.h"

#include <stddef.h>

static bool is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

enum { C_ZERO, C_DIGIT, C_MINUS, C_PLUS, C_DOT, C_E, C_BIGE, C_OTHER, NCLASS };

static unsigned num_class(unsigned char c) {
    static const char sym[] = "-+.eE";
    size_t i;
    if (is_digit(c)) return c == '0' ? C_ZERO : C_DIGIT;
    for (i = 0; sym[i] != '\0'; i++) {
        if (sym[i] == (char)c) return (unsigned)(C_MINUS + i);
    }
    return C_OTHER;
}

jpnum_t jpnum_start(unsigned char first) { return first == '-' ? JPNUM_SIGN : first == '0' ? JPNUM_ZERO : JPNUM_INT; }

jpnum_t jpnum_next(jpnum_t n, unsigned char c) {
    static const jpnum_t tab[JPNUM_EXP + 1][NCLASS] = {
        /* 0          1-9        -          +          .          e          E          other */
        {JPNUM_ZERO, JPNUM_INT, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD},       /* SIGN */
        {JPNUM_FRAC, JPNUM_FRAC, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD},      /* FRAC0 */
        {JPNUM_EXP, JPNUM_EXP, JPNUM_EXPS, JPNUM_EXPS, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD},      /* EXP0 */
        {JPNUM_EXP, JPNUM_EXP, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD, JPNUM_BAD},        /* EXPS */
        {JPNUM_BAD, JPNUM_BAD, JPNUM_END, JPNUM_END, JPNUM_FRAC0, JPNUM_EXP0, JPNUM_EXP0, JPNUM_END},    /* ZERO */
        {JPNUM_INT, JPNUM_INT, JPNUM_END, JPNUM_END, JPNUM_FRAC0, JPNUM_EXP0, JPNUM_EXP0, JPNUM_END},    /* INT */
        {JPNUM_FRAC, JPNUM_FRAC, JPNUM_END, JPNUM_END, JPNUM_END, JPNUM_EXP0, JPNUM_EXP0, JPNUM_END},    /* FRAC */
        {JPNUM_EXP, JPNUM_EXP, JPNUM_END, JPNUM_END, JPNUM_END, JPNUM_END, JPNUM_END, JPNUM_END},        /* EXP */
    };
    return tab[n][num_class(c)];
}

bool jpnum_complete(jpnum_t state) { return state >= JPNUM_ZERO; }
