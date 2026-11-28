/* Tests for jtok/jtok.h: value kinds, whitespace, single bytes and literals. Public header only. */
#include <stdint.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jtok/jtok.h"

#define MARK ((size_t)0x1234)

static jtok_kind_t want_kind(int c) {
    switch (c) {
    case '{': return JTOK_OBJECT;
    case '[': return JTOK_ARRAY;
    case '"': return JTOK_STRING;
    case 't':
    case 'f': return JTOK_BOOL;
    case 'n': return JTOK_NULL;
    case '-': return JTOK_NUMBER;
    default: return c >= '0' && c <= '9' ? JTOK_NUMBER : JTOK_NONE;
    }
}

static void t_kind_of_every_byte(ctest_t *t) {
    int c;
    for (c = 0; c < 256; c++) {
        CHECK_EQ_I64(t, jtok_kind((unsigned char)c), want_kind(c));
    }
    CHECK_EQ_I64(t, JTOK_NONE, 0);
    CHECK(t, JTOK_NULL != JTOK_BOOL && JTOK_NUMBER != JTOK_STRING && JTOK_ARRAY != JTOK_OBJECT);
}

static void t_skip_ws(ctest_t *t) {
    static const unsigned char s[] = " \t\n\r x\t";
    CHECK_EQ_U64(t, jtok_skip_ws(s, 6, 0), 5);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 6, 3), 5);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 6, 5), 5);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 6, 6), 6);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 5, 0), 5);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 4, 0), 4);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 0, 0), 0);
    /* whitespace past n is not skipped */
    CHECK_EQ_U64(t, jtok_skip_ws(s, 1, 0), 1);
    CHECK_EQ_U64(t, jtok_skip_ws(s, 7, 6), 7);
}

static void t_only_the_four_whitespace_bytes(ctest_t *t) {
    int c;
    for (c = 0; c < 256; c++) {
        unsigned char s[2] = {(unsigned char)c, ' '};
        size_t want = (c == ' ' || c == '\t' || c == '\n' || c == '\r') ? 2 : 0;
        CHECK_EQ_U64(t, jtok_skip_ws(s, 1, 0), want == 2 ? 1u : 0u);
        CHECK_EQ_U64(t, jtok_skip_ws(s, 2, 0), want == 2 ? 2u : 0u);
    }
}

static void t_byte_is(ctest_t *t) {
    static const unsigned char s[] = "ab";
    CHECK(t, jtok_byte_is(s, 2, 0, 'a'));
    CHECK(t, jtok_byte_is(s, 2, 1, 'b'));
    CHECK(t, !jtok_byte_is(s, 2, 0, 'b'));
    CHECK(t, !jtok_byte_is(s, 2, 1, 'a'));
    CHECK(t, !jtok_byte_is(s, 2, 2, '\0'));
    CHECK(t, !jtok_byte_is(s, 1, 1, 'b'));
    CHECK(t, !jtok_byte_is(s, 2, 3, '\0'));
    CHECK(t, !jtok_byte_is(s, 0, 0, 'a'));
}

typedef struct {
    const char *text; /* the whole input; the literal's first letter is at 0 */
    size_t n;         /* bytes visible */
    const char *rest;
    size_t len;
    bool ok;
    size_t at; /* end on success, error offset on failure */
} lit_case_t;

static void t_literal(ctest_t *t) {
    static const lit_case_t c[] = {
        {"null", 4, "ull", 3, true, 4},   {"nullx", 5, "ull", 3, true, 4}, {"true,", 5, "rue", 3, true, 4},
        {"false", 5, "alse", 4, true, 5}, {"nul", 3, "ull", 3, false, 3},   {"nu", 2, "ull", 3, false, 2},
        {"n", 1, "ull", 3, false, 1},     {"nulL", 4, "ull", 3, false, 3},  {"nxll", 4, "ull", 3, false, 1},
        {"nuxl", 4, "ull", 3, false, 2},  {"trUe", 4, "rue", 3, false, 2},  {"fals", 4, "alse", 4, false, 4},
        {"falsE", 5, "alse", 4, false, 4}, {"fAlse", 5, "alse", 4, false, 1}, {"nullnull", 3, "ull", 3, false, 3},
    };
    size_t i;
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        jtok_rest_t rest = {c[i].rest, c[i].len};
        jtok_lit_result_t res = {MARK, MARK};
        size_t end, err;
        bool ok = jtok_literal((const unsigned char *)c[i].text, c[i].n, 1, rest, &res);
        end = res.end;
        err = res.err;
        CHECK(t, ok == c[i].ok);
        CHECK_EQ_U64(t, ok ? end : err, c[i].at);
        CHECK_EQ_U64(t, ok ? err : end, MARK);
    }
}

static void t_literal_behind_an_offset(ctest_t *t) {
    static const unsigned char s[] = "[nul,null]";
    static const jtok_rest_t ull = {"ull", 3}, none = {"", 0};
    jtok_lit_result_t r = {MARK, MARK};
    size_t end, err;
    CHECK(t, !jtok_literal(s, 10, 2, ull, &r));
    err = r.err;
    CHECK_EQ_U64(t, err, 4);
    CHECK(t, jtok_literal(s, 10, 6, ull, &r));
    end = r.end;
    CHECK_EQ_U64(t, end, 9);
    /* an empty rest matches at once, even at the end */
    CHECK(t, jtok_literal(s, 10, 10, none, &r));
    end = r.end;
    CHECK_EQ_U64(t, end, 10);
}

CTEST_SUITE("jtok",
    {"kind_of_every_byte", t_kind_of_every_byte},
    {"skip_ws", t_skip_ws},
    {"only_the_four_whitespace_bytes", t_only_the_four_whitespace_bytes},
    {"byte_is", t_byte_is},
    {"literal", t_literal},
    {"literal_behind_an_offset", t_literal_behind_an_offset})
