/* Tests for jpnum.h: the number grammar state machine. Every state against all 256 input bytes (checked against a
 * model of the grammar written from the header), the start states, jpnum_complete for every state, and whole
 * numbers fed byte by byte. Public header only. */
#include <stddef.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jpnum/jpnum.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))

static bool digit(unsigned c) { return c >= '0' && c <= '9'; }

/* The grammar -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)? as a model: the result of byte c in `state`. */
static jpnum_t model(jpnum_t state, unsigned c) {
    bool e = c == 'e' || c == 'E';
    switch (state) {
    case JPNUM_SIGN: return c == '0' ? JPNUM_ZERO : digit(c) ? JPNUM_INT : JPNUM_BAD;
    case JPNUM_FRAC0: return digit(c) ? JPNUM_FRAC : JPNUM_BAD;
    case JPNUM_EXP0: return digit(c) ? JPNUM_EXP : (c == '+' || c == '-') ? JPNUM_EXPS : JPNUM_BAD;
    case JPNUM_EXPS: return digit(c) ? JPNUM_EXP : JPNUM_BAD;
    case JPNUM_ZERO: return digit(c) ? JPNUM_BAD : c == '.' ? JPNUM_FRAC0 : e ? JPNUM_EXP0 : JPNUM_END;
    case JPNUM_INT: return digit(c) ? JPNUM_INT : c == '.' ? JPNUM_FRAC0 : e ? JPNUM_EXP0 : JPNUM_END;
    case JPNUM_FRAC: return digit(c) ? JPNUM_FRAC : e ? JPNUM_EXP0 : JPNUM_END;
    default: return digit(c) ? JPNUM_EXP : JPNUM_END;
    }
}

/* Feeds s (s[0] starts the number) and stops at the first END or BAD. *used = bytes taken into the number
 * (END: not counting the byte that ended it). Returns the last result: a state, JPNUM_END or JPNUM_BAD. */
static jpnum_t scan(const char *s, size_t *used) {
    size_t n = strlen(s), i;
    jpnum_t st = jpnum_start((unsigned char)s[0]);
    for (i = 1; i < n; i++) {
        jpnum_t nx = jpnum_next(st, (unsigned char)s[i]);
        if (nx == JPNUM_END || nx == JPNUM_BAD) {
            *used = i;
            return nx;
        }
        st = nx;
    }
    *used = n;
    return st;
}

/* A text that reaches each state, in the enum's order. */
static const char *const k_reach[] = {"-", "0.", "0e", "0e+", "0", "1", "0.1", "0e1"};
static const jpnum_t k_state[] = {JPNUM_SIGN, JPNUM_FRAC0, JPNUM_EXP0, JPNUM_EXPS, JPNUM_ZERO, JPNUM_INT, JPNUM_FRAC, JPNUM_EXP};

static void t_reach_each_state(ctest_t *t) {
    size_t i, used;
    for (i = 0; i < NELEM(k_reach); i++) {
        CHECK_EQ_I64(t, scan(k_reach[i], &used), k_state[i]);
        CHECK_EQ_U64(t, used, strlen(k_reach[i]));
    }
    CHECK_EQ_I64(t, scan("-1", &used), JPNUM_INT);
    CHECK_EQ_I64(t, scan("-0", &used), JPNUM_ZERO);
    CHECK_EQ_I64(t, scan("-12", &used), JPNUM_INT);
    CHECK_EQ_I64(t, scan("1E5", &used), JPNUM_EXP);
    CHECK_EQ_I64(t, scan("1e-5", &used), JPNUM_EXP);
    CHECK_EQ_I64(t, scan("1E", &used), JPNUM_EXP0);
    CHECK_EQ_I64(t, scan("1e-", &used), JPNUM_EXPS);
}

static void t_every_state_every_byte(ctest_t *t) {
    size_t s;
    unsigned c;
    size_t wrong = 0;
    for (s = 0; s < NELEM(k_state); s++) {
        for (c = 0; c < 256; c++) {
            jpnum_t got = jpnum_next(k_state[s], (unsigned char)c);
            if (got != model(k_state[s], c)) {
                wrong++;
                CHECK_EQ_I64(t, got, model(k_state[s], c));   /* names the state through the failing line */
                CHECK_EQ_U64(t, c, s);                         /* and the byte (c) and the state index (s) */
            }
        }
    }
    CHECK_EQ_U64(t, wrong, 0);   /* every (state, byte) pair matches the grammar */
}

static void t_digit_boundaries(ctest_t *t) {
    static const unsigned char just_out[] = {'/', ':', 0x00, 0x2F, 0x3A, 0xB0, 0xB9, 0xFF, 'a', '@'};
    size_t i, s;
    for (s = 0; s < NELEM(k_state); s++) {
        for (i = 0; i < NELEM(just_out); i++) {
            jpnum_t got = jpnum_next(k_state[s], just_out[i]);
            CHECK_EQ_I64(t, got, model(k_state[s], just_out[i]));
            CHECK(t, got != JPNUM_INT && got != JPNUM_FRAC && got != JPNUM_EXP && got != JPNUM_ZERO);
        }
    }
    CHECK_EQ_I64(t, jpnum_next(JPNUM_SIGN, '0'), JPNUM_ZERO);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_SIGN, '1'), JPNUM_INT);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_SIGN, '9'), JPNUM_INT);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_SIGN, '/'), JPNUM_BAD);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_SIGN, ':'), JPNUM_BAD);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_INT, '0'), JPNUM_INT);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_INT, '9'), JPNUM_INT);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_INT, '/'), JPNUM_END);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_INT, ':'), JPNUM_END);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_FRAC0, '0'), JPNUM_FRAC);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_FRAC0, '9'), JPNUM_FRAC);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_EXP0, '0'), JPNUM_EXP);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_EXP0, '9'), JPNUM_EXP);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_EXPS, '0'), JPNUM_EXP);
    CHECK_EQ_I64(t, jpnum_next(JPNUM_EXPS, '9'), JPNUM_EXP);
}

static void t_start(ctest_t *t) {
    unsigned c;
    CHECK_EQ_I64(t, jpnum_start('-'), JPNUM_SIGN);
    CHECK_EQ_I64(t, jpnum_start('0'), JPNUM_ZERO);
    for (c = '1'; c <= '9'; c++) {
        CHECK_EQ_I64(t, jpnum_start((unsigned char)c), JPNUM_INT);
    }
}

static void t_complete(ctest_t *t) {
    CHECK(t, !jpnum_complete(JPNUM_SIGN));
    CHECK(t, !jpnum_complete(JPNUM_FRAC0));
    CHECK(t, !jpnum_complete(JPNUM_EXP0));
    CHECK(t, !jpnum_complete(JPNUM_EXPS));
    CHECK(t, jpnum_complete(JPNUM_ZERO));
    CHECK(t, jpnum_complete(JPNUM_INT));
    CHECK(t, jpnum_complete(JPNUM_FRAC));
    CHECK(t, jpnum_complete(JPNUM_EXP));
}

static void t_whole_numbers(ctest_t *t) {
    static const char *const good[] = {"0", "-0", "7", "10", "-10", "123456789", "0.5", "-0.5", "1.0", "10.01", "0e0",
                                       "0E0", "1e5", "1E5", "1e+5", "1e-5", "1E-05", "-1.5e10", "0.0e-0", "9.99E+99"};
    static const char *const bad[] = {"-", "1.", "1e", "1E", "1e+", "1e-", "0.", "0e"};
    static const char *const stop[] = {"1,", "1}", "1 ", "0]", "-0\n", "1.5,", "1e5,", "0 1", "1.5.", "1e5e", "1e5.", "12-", "1.5+"};
    static const char *const stop_at[] = {"1", "1", "1", "0", "-0", "1.5", "1e5", "0", "1.5", "1e5", "1e5", "12", "1.5"};
    size_t i, used;
    for (i = 0; i < NELEM(good); i++) {
        jpnum_t r = scan(good[i], &used);
        CHECK(t, r != JPNUM_END && r != JPNUM_BAD);
        CHECK_EQ_U64(t, used, strlen(good[i]));
        CHECK(t, jpnum_complete(r));
    }
    for (i = 0; i < NELEM(bad); i++) {
        jpnum_t r = scan(bad[i], &used);
        CHECK(t, r != JPNUM_END && r != JPNUM_BAD);
        CHECK_EQ_U64(t, used, strlen(bad[i]));
        CHECK(t, !jpnum_complete(r));   /* cut off: not a number at the end of the input */
    }
    for (i = 0; i < NELEM(stop); i++) {
        jpnum_t r = scan(stop[i], &used);
        CHECK_EQ_I64(t, r, JPNUM_END);
        CHECK_EQ_U64(t, used, strlen(stop_at[i]));
    }
    CHECK_EQ_I64(t, scan("-.5", &used), JPNUM_BAD);
    CHECK_EQ_U64(t, used, 1);
    CHECK_EQ_I64(t, scan("01", &used), JPNUM_BAD);
    CHECK_EQ_U64(t, used, 1);
    CHECK_EQ_I64(t, scan("-01", &used), JPNUM_BAD);
    CHECK_EQ_U64(t, used, 2);
    CHECK_EQ_I64(t, scan("00", &used), JPNUM_BAD);
    CHECK_EQ_I64(t, scan("1.e5", &used), JPNUM_BAD);
    CHECK_EQ_U64(t, used, 2);
    CHECK_EQ_I64(t, scan("1e+-5", &used), JPNUM_BAD);
    CHECK_EQ_U64(t, used, 3);
    CHECK_EQ_I64(t, scan("1e.5", &used), JPNUM_BAD);
    CHECK_EQ_I64(t, scan("--1", &used), JPNUM_BAD);
    CHECK_EQ_I64(t, scan("-+1", &used), JPNUM_BAD);
    CHECK_EQ_I64(t, scan("0.e1", &used), JPNUM_BAD);
    CHECK_EQ_I64(t, scan("0x1", &used), JPNUM_END);
    CHECK_EQ_U64(t, used, 1);
}

CTEST_SUITE("jpnum",
    {"reach_each_state", t_reach_each_state},
    {"every_state_every_byte", t_every_state_every_byte},
    {"digit_boundaries", t_digit_boundaries},
    {"start", t_start},
    {"complete", t_complete},
    {"whole_numbers", t_whole_numbers})
