/* Tests for jstr/jstr.h that only exercise the JSTR_E_LIMIT refusal, in a binary of their own: a decoder that
 * reports this refusal wrongly must fail a check here (no input below is malformed), instead of looping or
 * crashing on a malformed-input test of the main suite. Public header only. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jstr/jstr.h"

#define MARK ((size_t)0x1234)

typedef struct {
    jstr_err_t e;
    size_t end, len, err;
} lim_t;

static lim_t decode(const char *in, size_t start, size_t max, char *dst) {
    jstr_span_t span;
    jstr_result_t out = {MARK, MARK, MARK};
    lim_t r;
    span.s = (const unsigned char *)in;
    span.n = strlen(in);
    r.e = jstr_decode(span, start, max, dst, &out);
    r.end = out.end;
    r.len = out.out_len;
    r.err = out.err;
    return r;
}

static void want_limit(ctest_t *t, const char *in, size_t start, size_t max, size_t at) {
    char dst[32];
    lim_t a = decode(in, start, max, NULL);
    lim_t b = decode(in, start, max, dst);
    CHECK_EQ_I64(t, a.e, JSTR_E_LIMIT);
    CHECK_EQ_U64(t, a.err, at);
    CHECK_EQ_U64(t, a.end, MARK);
    CHECK_EQ_U64(t, a.len, MARK);
    CHECK_EQ_I64(t, b.e, JSTR_E_LIMIT);
    CHECK_EQ_U64(t, b.err, at);
    CHECK_EQ_U64(t, b.end, MARK);
    CHECK_EQ_U64(t, b.len, MARK);
}

static void want_ok(ctest_t *t, const char *in, size_t start, size_t max, size_t end, size_t len) {
    lim_t a = decode(in, start, max, NULL);
    CHECK_EQ_I64(t, a.e, JSTR_OK);
    CHECK_EQ_U64(t, a.end, end);
    CHECK_EQ_U64(t, a.len, len);
    CHECK_EQ_U64(t, a.err, MARK);
}

static void t_limit_offset_is_opening_quote(ctest_t *t) {
    want_limit(t, "\"a\"", 0, 0, 0);
    want_limit(t, "\"abc\"", 0, 2, 0);
    want_limit(t, "xx\"abc\"", 2, 2, 2);
    want_limit(t, "\"\\u00e9\"", 0, 1, 0);
    want_limit(t, "\"\\ud83d\\ude00\"", 0, 3, 0);
}

static void t_limit_boundary(ctest_t *t) {
    want_ok(t, "\"\"", 0, 0, 2, 0);
    want_ok(t, "\"abc\"", 0, 3, 5, 3);
    want_ok(t, "xx\"abc\"", 2, 3, 7, 3);
    want_ok(t, "\"\\u00e9\"", 0, 2, 8, 2);
    want_ok(t, "\"\\ud83d\\ude00\"", 0, 4, 14, 4);
}

CTEST_SUITE("jstr_limit",
    {"limit_offset_is_opening_quote", t_limit_offset_is_opening_quote},
    {"limit_boundary", t_limit_boundary})
