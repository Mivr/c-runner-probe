/* Tests for jlex.h: the byte-level JSON token scanner. Strings (escapes, surrogate pairs, strict UTF-8, controls,
 * the max_string and scratch limits and which of the two is reported), numbers (verbatim text, the byte that ends
 * one, malformed and cut-off ones, scratch), literals, the activity flag, reuse of one scanner, and the offsets (which
 * are the caller's, 64-bit). Public header only. Every unit is fed one byte at a time, as jpull does. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jlex/jlex.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define BIG SIZE_MAX
#define ALL ((size_t)-1) /* "used" = the whole input */
#define SCR 64u

static unsigned char g_scr[SCR];

typedef struct {
    const char *doc;
    size_t n;
    size_t cap, maxs;
    jlex_res_t res;
    jlex_err_t err; /* when res is JLEX_ERR */
    uint64_t off;   /* jlex_off, relative to the first byte of the doc */
    const char *text;
    size_t tlen;
    size_t used; /* bytes taken from the doc: those consumed (a NUM ended by a byte does not consume it) */
} row_t;

/* doc, cap, maxs, result, error, offset, expected text, used */
#define R(doc, cap, maxs, res, err, off, text, used) \
    {(doc), sizeof(doc) - 1, (cap), (maxs), (res), (err), (off), (text), sizeof(text) - 1, (used)}
#define NOERR ((jlex_err_t)0)

typedef struct {
    jlex_res_t res;
    jlex_err_t err;
    uint64_t off;
    char text[SCR + 1];
    size_t tlen;
    size_t used;
    bool active_after;
} got_t;

static void snap(const jlex_t *lx, jlex_res_t r, got_t *g) {
    core_str_t s = jlex_text(lx);
    g->res = r;
    g->err = r == JLEX_ERR ? jlex_err(lx) : NOERR;
    g->off = jlex_off(lx);
    g->tlen = 0;
    if (r == JLEX_STR || r == JLEX_NUM) {
        g->tlen = s.len < SCR ? s.len : SCR;
        if (g->tlen > 0) {
            memcpy(g->text, s.ptr, g->tlen);
        }
    }
    g->active_after = jlex_active(lx);
}

/* Starts the unit at doc[0] (offset base) and feeds the rest byte by byte until a result other than JLEX_MORE;
 * if the doc ends first, calls jlex_end(base + n). */
static void begin_unit(jlex_t *lx, const char *doc, uint64_t base, jlex_res_t *r) {
    unsigned char c = (unsigned char)doc[0];
    *r = JLEX_MORE;
    if (c == '"') {
        jlex_str(lx, base);
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        *r = jlex_num(lx, c, base);
    } else {
        jlex_lit(lx, c, base);
    }
}

static void lex(const row_t *row, uint64_t base, got_t *g) {
    jlex_t lx;
    jlex_res_t r;
    size_t i = 1;
    jlex_init(&lx, row->cap == 0 ? NULL : g_scr, row->cap, row->maxs);
    begin_unit(&lx, row->doc, base, &r);
    g->used = 1;
    while (r == JLEX_MORE && jlex_active(&lx) && i < row->n) {
        r = jlex_byte(&lx, (unsigned char)row->doc[i], base + i);
        if (r == JLEX_NUM) {
            g->used = i;
        } else {
            g->used = i + 1;
        }
        i++;
    }
    if (r == JLEX_MORE && jlex_active(&lx)) {
        r = jlex_end(&lx, base + row->n);
        g->used = row->n;
    }
    snap(&lx, r, g);
}

static void check_row(ctest_t *t, const row_t *row, uint64_t base) {
    got_t g;
    lex(row, base, &g);
    CHECK_EQ_I64(t, g.res, row->res);
    if (row->res == JLEX_ERR) {
        CHECK_EQ_I64(t, g.err, row->err);
    }
    CHECK_EQ_U64(t, g.off, base + row->off);
    if (row->res == JLEX_STR || row->res == JLEX_NUM) {
        CHECK_EQ_U64(t, g.tlen, row->tlen);
        CHECK_EQ_MEM(t, g.text, g.tlen, row->text, row->tlen);
    }
    CHECK_EQ_U64(t, g.used, row->used == ALL ? row->n : row->used);
    if (row->res != JLEX_ERR) {
        CHECK(t, !g.active_after);   /* a finished unit leaves the scanner idle */
    }
}

static void run_rows(ctest_t *t, const row_t *rows, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        check_row(t, &rows[i], 0);
        check_row(t, &rows[i], 1000);
        check_row(t, &rows[i], 0x100000007ull);   /* offsets are 64-bit and the caller's */
    }
}

static void t_err_codes(ctest_t *t) {
    CHECK_EQ_I64(t, JLEX_E_SYNTAX, 1);
    CHECK_EQ_I64(t, JLEX_E_LIMIT, 3);
    CHECK_EQ_I64(t, JLEX_E_NOMEM, 4);
    CHECK_EQ_I64(t, JLEX_E_UTF8, 5);
    CHECK_EQ_I64(t, JLEX_E_NUMBER, 6);
}

static void t_string_basic(ctest_t *t) {
    static const row_t rows[] = {
        R("\"abc\"", SCR, BIG, JLEX_STR, NOERR, 0, "abc", ALL),
        R("\"\"", SCR, BIG, JLEX_STR, NOERR, 0, "", ALL),
        R("\"a b\"", SCR, BIG, JLEX_STR, NOERR, 0, "a b", ALL),
        R("\"abc\"xyz", SCR, BIG, JLEX_STR, NOERR, 0, "abc", 5),   /* the closing quote ends it: the rest is not read */
        R("\"\x7f\"", SCR, BIG, JLEX_STR, NOERR, 0, "\x7f", ALL),
        R("\" \"", SCR, BIG, JLEX_STR, NOERR, 0, " ", ALL),
        R("\"/'\"", SCR, BIG, JLEX_STR, NOERR, 0, "/'", ALL),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_simple_escapes(ctest_t *t) {
    static const row_t rows[] = {
        R("\"\\\"\"", SCR, BIG, JLEX_STR, NOERR, 0, "\"", ALL),
        R("\"\\\\\"", SCR, BIG, JLEX_STR, NOERR, 0, "\\", ALL),
        R("\"\\/\"", SCR, BIG, JLEX_STR, NOERR, 0, "/", ALL),
        R("\"\\b\"", SCR, BIG, JLEX_STR, NOERR, 0, "\b", ALL),
        R("\"\\f\"", SCR, BIG, JLEX_STR, NOERR, 0, "\f", ALL),
        R("\"\\n\"", SCR, BIG, JLEX_STR, NOERR, 0, "\n", ALL),
        R("\"\\r\"", SCR, BIG, JLEX_STR, NOERR, 0, "\r", ALL),
        R("\"\\t\"", SCR, BIG, JLEX_STR, NOERR, 0, "\t", ALL),
        R("\"a\\nb\\tc\"", SCR, BIG, JLEX_STR, NOERR, 0, "a\nb\tc", ALL),
        R("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", SCR, BIG, JLEX_STR, NOERR, 0, "\"\\/\b\f\n\r\t", ALL),
        /* bad escapes: SYNTAX at the byte after the backslash */
        R("\"\\a\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\x\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\0\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\B\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\F\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\N\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\R\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\T\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\U0041\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\'\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"\\ \"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"ab\\x\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", 5),
        R("\"\\\n\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_unicode_escapes(ctest_t *t) {
    static const row_t rows[] = {
        R("\"\\u0041\"", SCR, BIG, JLEX_STR, NOERR, 0, "A", ALL),
        R("\"\\u0000\"", SCR, BIG, JLEX_STR, NOERR, 0, "\0", ALL),
        R("\"\\u001f\"", SCR, BIG, JLEX_STR, NOERR, 0, "\x1f", ALL),
        R("\"\\u0022\"", SCR, BIG, JLEX_STR, NOERR, 0, "\"", ALL),
        R("\"\\u007f\"", SCR, BIG, JLEX_STR, NOERR, 0, "\x7f", ALL),
        R("\"\\u0080\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xc2\x80", ALL),
        R("\"\\u00e9\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xc3\xa9", ALL),
        R("\"\\u00E9\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xc3\xa9", ALL),
        R("\"\\u07ff\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xdf\xbf", ALL),
        R("\"\\u0800\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xe0\xa0\x80", ALL),
        R("\"\\u20ac\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xe2\x82\xac", ALL),
        R("\"\\ud7ff\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xed\x9f\xbf", ALL),
        R("\"\\ue000\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xee\x80\x80", ALL),
        R("\"\\uffff\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xef\xbf\xbf", ALL),
        R("\"\\u0030\\u0039\\u0061\\u0066\\u0041\\u0046\"", SCR, BIG, JLEX_STR, NOERR, 0, "09afAF", ALL),
        R("\"a\\u00e9b\"", SCR, BIG, JLEX_STR, NOERR, 0, "a\xc3\xa9" "b", ALL),
        /* surrogate pairs */
        R("\"\\ud800\\udc00\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x90\x80\x80", ALL),
        R("\"\\udbff\\udfff\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf4\x8f\xbf\xbf", ALL),
        R("\"\\ud83d\\ude00\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x9f\x98\x80", ALL),
        R("\"\\uD83D\\uDE00\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x9f\x98\x80", ALL),
        R("\"\\ud800\\udfff\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x90\x8f\xbf", ALL),
        R("\"\\udbff\\udc00\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf4\x8f\xb0\x80", ALL),
        R("\"\\ud801\\udc37\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x90\x90\xb7", ALL),
        R("\"x\\ud83d\\ude00y\"", SCR, BIG, JLEX_STR, NOERR, 0, "x\xf0\x9f\x98\x80y", ALL),
        /* non-hex digit in each of the four places, and at the boundaries of the hex classes */
        R("\"\\uG041\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", 4),
        R("\"\\u0G41\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", 5),
        R("\"\\u00G1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u004G\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 6, "", 7),
        R("\"\\u 041\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", 4),
        R("\"\\u00g1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u00/1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u00:1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u00@1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u00`1\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"\\u00\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_bad_surrogates(ctest_t *t) {
    static const row_t rows[] = {
        /* a lone low surrogate: UTF8 at its backslash, reported when its last digit is read */
        R("\"\\udc00\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 7),
        R("\"\\udfff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 7),
        R("\"\\udc00\\ud800\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 7),
        R("\"ab\\udc00cd\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 3, "", 9),
        R("\"\xc3\xa9\\udc00\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 3, "", 9),
        /* a high surrogate not followed by a low surrogate escape: UTF8 at the high escape's backslash */
        R("\"\\ud800\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 8),
        R("\"\\ud800x\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 8),
        R("\"\\ud800\\n\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 9),
        R("\"\\ud800\\\\\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 9),
        R("\"\\ud800u\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 8),
        R("\"a\\ud800\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 2, "", 9),
        R("\"\\ud800\\u0041\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        R("\"\\ud800\\ud800\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        R("\"\\ud800\\udbff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        R("\"\\ud800\\ue000\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        R("\"\\ud800\\uffff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        R("\"\\ud800\\u00zz\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 12),
        R("\"\\ud800\\uzz00\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 10),
        R("\"\\udbff\\udbff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 13),
        /* the input ends right after a high surrogate */
        R("\"\\ud800", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", ALL),
        R("\"ab\\udbff", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 3, "", ALL),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_controls_and_cut(ctest_t *t) {
    static const row_t rows[] = {
        R("\"\x01\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("\"\x1f\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("\"\n\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("\"\t\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("\"a\x00" "b\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("\"abc\r\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", 5),
        /* cut off: SYNTAX at the total */
        R("\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", ALL),
        R("\"abc", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", ALL),
        R("\"\\", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", ALL),
        R("\"ab\\", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", ALL),
        R("\"\\u", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", ALL),
        R("\"\\u00", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 5, "", ALL),
        R("\"\\u004", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 6, "", ALL),
        R("\"\\\"", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", ALL),   /* an escaped quote does not close it */
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_utf8(ctest_t *t) {
    static const row_t rows[] = {
        R("\"\xc2\x80\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xc2\x80", ALL),
        R("\"\xdf\xbf\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xdf\xbf", ALL),
        R("\"\xc3\xa9\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xc3\xa9", ALL),
        R("\"\xe0\xa0\x80\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xe0\xa0\x80", ALL),
        R("\"\xed\x9f\xbf\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xed\x9f\xbf", ALL),
        R("\"\xee\x80\x80\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xee\x80\x80", ALL),
        R("\"\xef\xbf\xbf\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xef\xbf\xbf", ALL),
        R("\"\xf0\x90\x80\x80\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf0\x90\x80\x80", ALL),
        R("\"\xf4\x8f\xbf\xbf\"", SCR, BIG, JLEX_STR, NOERR, 0, "\xf4\x8f\xbf\xbf", ALL),
        R("\"a\xc3\xa9z\xe2\x82\xac\"", SCR, BIG, JLEX_STR, NOERR, 0, "a\xc3\xa9z\xe2\x82\xac", ALL),
        /* invalid: UTF8 at the lead byte, reported when the sequence is complete (or at once for a lone trail/lead) */
        R("\"\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 2),
        R("\"\xbf\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 2),
        R("\"\xc0\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 2),
        R("\"\xc1\xbf\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 2),
        R("\"\xc3\x28\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 3),
        R("\"\xc3\xc3\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 3),
        R("\"\xe0\x9f\xbf\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xe0\x80\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xed\xa0\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xed\xbf\xbf\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xe2\x82\x41\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xe2\x41\x82\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xf0\x8f\xbf\xbf\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xf0\x80\x80\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xf4\x90\x80\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xf5\x80\x80\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xf0\x9f\x98\x41\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xf8\x88\x80\x80\x80\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xff\xff\xff\xff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"ab\xc3\x28\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 3, "", 5),
        R("\"\xc3\xa9\xff\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 3, "", 5),
        /* a sequence cut by the closing quote or by the end of the input: at its lead byte */
        R("\"\xc3\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 3),
        R("\"\xe2\x82\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 4),
        R("\"\xf0\x9f\x98\"", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", 5),
        R("\"\xc3", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", ALL),
        R("\"\xe2\x82", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", ALL),
        R("\"\xf0\x9f\x98", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", ALL),
        R("\"abc\xe2\x82", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 4, "", ALL),
        R("\"\xf0", SCR, BIG, JLEX_ERR, JLEX_E_UTF8, 1, "", ALL),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_string_limits(ctest_t *t) {
    static const row_t rows[] = {
        /* max_string < cap: LIMIT, as soon as the decoded length first exceeds it, in input order */
        R("\"abc\"", 16, 3, JLEX_STR, NOERR, 0, "abc", ALL),
        R("\"abcd\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 5),
        R("\"abcd\\x\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 5),
        R("\"abc\\x\"", 16, 3, JLEX_ERR, JLEX_E_SYNTAX, 5, "", 6),
        R("\"a\\u00e9\"", 16, 3, JLEX_STR, NOERR, 0, "a\xc3\xa9", ALL),
        R("\"ab\\u00e9\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 9),
        R("\"\\ud83d\\ude00\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 13),
        R("\"\\ud83d\\ude00\"", 16, 4, JLEX_STR, NOERR, 0, "\xf0\x9f\x98\x80", ALL),
        R("\"\xc3\xa9\xc3\xa9\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 5),
        R("\"\xc3\xa9\xc3\xa9\"", 16, 4, JLEX_STR, NOERR, 0, "\xc3\xa9\xc3\xa9", ALL),
        R("\"abc\\n\"", 16, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 6),
        R("\"\"", 8, 0, JLEX_STR, NOERR, 0, "", ALL),
        R("\"a\"", 8, 0, JLEX_ERR, JLEX_E_LIMIT, 0, "", 2),
        R("\"abcd\"", 4, 3, JLEX_ERR, JLEX_E_LIMIT, 0, "", 5),
        R("\"abc\"", 4, 3, JLEX_STR, NOERR, 0, "abc", ALL),
        /* max_string >= cap: only the scratch limits, NOMEM */
        R("\"abc\"", 3, BIG, JLEX_STR, NOERR, 0, "abc", ALL),
        R("\"abcd\"", 3, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 5),
        R("\"abcde\"", 4, 4, JLEX_ERR, JLEX_E_NOMEM, 0, "", 6),
        R("\"abcd\"", 4, 4, JLEX_STR, NOERR, 0, "abcd", ALL),
        R("\"abcd\"", 3, 4, JLEX_ERR, JLEX_E_NOMEM, 0, "", 5),
        R("\"abc\"", 3, 4, JLEX_STR, NOERR, 0, "abc", ALL),
        R("\"abcdefg\"", 3, 5, JLEX_ERR, JLEX_E_NOMEM, 0, "", 5),
        R("\"12345678\"", 8, 8, JLEX_STR, NOERR, 0, "12345678", ALL),
        R("\"123456789\"", 8, 8, JLEX_ERR, JLEX_E_NOMEM, 0, "", 10),
        R("\"ab\\u00e9\"", 3, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 9),
        R("\"a\\u00e9\"", 3, BIG, JLEX_STR, NOERR, 0, "a\xc3\xa9", ALL),
        R("\"abcd\\x\"", 3, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 5),
        /* no scratch at all */
        R("\"\"", 0, BIG, JLEX_STR, NOERR, 0, "", ALL),
        R("\"a\"", 0, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 2),
        R("\"a\"", 0, 0, JLEX_ERR, JLEX_E_NOMEM, 0, "", 2),
        R("\"\"", 0, 0, JLEX_STR, NOERR, 0, "", ALL),
        /* the limit counts decoded bytes, not input bytes */
        R("\"\\u0041\\u0042\"", 2, BIG, JLEX_STR, NOERR, 0, "AB", ALL),
        R("\"\\u0041\\u0042\\u0043\"", 2, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 19),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_numbers(ctest_t *t) {
    static const row_t rows[] = {
        /* complete at the end of the input */
        R("0", SCR, BIG, JLEX_NUM, NOERR, 0, "0", ALL),
        R("-0", SCR, BIG, JLEX_NUM, NOERR, 0, "-0", ALL),
        R("7", SCR, BIG, JLEX_NUM, NOERR, 0, "7", ALL),
        R("-12.5e+3", SCR, BIG, JLEX_NUM, NOERR, 0, "-12.5e+3", ALL),
        R("0.0", SCR, BIG, JLEX_NUM, NOERR, 0, "0.0", ALL),
        R("1E-05", SCR, BIG, JLEX_NUM, NOERR, 0, "1E-05", ALL),
        R("123456789", SCR, BIG, JLEX_NUM, NOERR, 0, "123456789", ALL),
        /* completed by the next byte, which is not consumed */
        R("12,", SCR, BIG, JLEX_NUM, NOERR, 0, "12", 2),
        R("12]", SCR, BIG, JLEX_NUM, NOERR, 0, "12", 2),
        R("12}", SCR, BIG, JLEX_NUM, NOERR, 0, "12", 2),
        R("12 ", SCR, BIG, JLEX_NUM, NOERR, 0, "12", 2),
        R("-12.5e+3 ", SCR, BIG, JLEX_NUM, NOERR, 0, "-12.5e+3", 8),
        R("1E5]", SCR, BIG, JLEX_NUM, NOERR, 0, "1E5", 3),
        R("0.5}", SCR, BIG, JLEX_NUM, NOERR, 0, "0.5", 3),
        R("7x", SCR, BIG, JLEX_NUM, NOERR, 0, "7", 1),
        R("0,", SCR, BIG, JLEX_NUM, NOERR, 0, "0", 1),
        R("-0,", SCR, BIG, JLEX_NUM, NOERR, 0, "-0", 2),
        R("1.5.", SCR, BIG, JLEX_NUM, NOERR, 0, "1.5", 3),
        R("1e5e", SCR, BIG, JLEX_NUM, NOERR, 0, "1e5", 3),
        R("1-", SCR, BIG, JLEX_NUM, NOERR, 0, "1", 1),
        R("1+", SCR, BIG, JLEX_NUM, NOERR, 0, "1", 1),
        /* malformed: NUMBER at the bad byte */
        R("-x", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("-,", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("-.5", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("--1", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("-+1", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("01", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("00", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("-01", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        R("1.,", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        R("1.e5", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        R("0.e1", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        R("1e+-5", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 3, "", 4),
        R("1e+x", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 3, "", 4),
        R("1e.5", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        R("1ex", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", 3),
        /* cut off by the end of the input: NUMBER at the total */
        R("-", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", ALL),
        R("1.", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", ALL),
        R("1e", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", ALL),
        R("1E", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 2, "", ALL),
        R("1e+", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 3, "", ALL),
        R("1e-", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 3, "", ALL),
        R("-1.5e", SCR, BIG, JLEX_ERR, JLEX_E_NUMBER, 5, "", ALL),
        /* the number text is limited by the scratch only (never by max_string); it is not decoded */
        R("12345", SCR, 1, JLEX_NUM, NOERR, 0, "12345", ALL),
        R("123,", 3, BIG, JLEX_NUM, NOERR, 0, "123", 3),
        R("123", 3, BIG, JLEX_NUM, NOERR, 0, "123", ALL),
        R("1234", 3, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 4),
        R("1234,", 3, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 4),
        R("-1", 1, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 2),
        R("5", 1, BIG, JLEX_NUM, NOERR, 0, "5", ALL),
        R("5,", 1, BIG, JLEX_NUM, NOERR, 0, "5", 1),
        R("-x", 1, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", 2),
        R("-", 1, BIG, JLEX_ERR, JLEX_E_NUMBER, 1, "", ALL),
        R("1", 0, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 1),   /* jlex_num itself fails: no scratch at all */
        R("-", 0, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 1),
        R("1.5e+10", 7, BIG, JLEX_NUM, NOERR, 0, "1.5e+10", ALL),
        R("1.5e+10", 6, BIG, JLEX_ERR, JLEX_E_NOMEM, 0, "", 7),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_literals(ctest_t *t) {
    static const row_t rows[] = {
        R("true", SCR, BIG, JLEX_TRUE, NOERR, 0, "", ALL),
        R("false", SCR, BIG, JLEX_FALSE, NOERR, 0, "", ALL),
        R("null", SCR, BIG, JLEX_NULL, NOERR, 0, "", ALL),
        R("truex", SCR, BIG, JLEX_TRUE, NOERR, 0, "", 4),   /* the last letter ends it; the rest is not read */
        R("false,", SCR, BIG, JLEX_FALSE, NOERR, 0, "", 5),
        R("nullnull", SCR, BIG, JLEX_NULL, NOERR, 0, "", 4),
        R("true", 0, 0, JLEX_TRUE, NOERR, 0, "", ALL),     /* literals need no scratch */
        R("trux", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", 4),
        R("tru", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", ALL),
        R("t", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", ALL),
        R("tXue", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("trXe", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("tRUE", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("fals", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", ALL),
        R("falsy", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 4, "", 5),
        R("frue", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("fAlse", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("faLse", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("nul", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", ALL),
        R("nulL", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 3, "", 4),
        R("nall", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("ntrue", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("nuLl", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("trie", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 2, "", 3),
        R("ttrue", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
        R("fnull", SCR, BIG, JLEX_ERR, JLEX_E_SYNTAX, 1, "", 2),
    };
    run_rows(t, rows, NELEM(rows));
}

static void t_more_and_active(ctest_t *t) {
    jlex_t lx;
    jlex_init(&lx, g_scr, SCR, BIG);
    CHECK(t, !jlex_active(&lx));
    jlex_str(&lx, 5);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, 'a', 6), JLEX_MORE);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, '\\', 7), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'u', 8), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '0', 9), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '0', 10), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '4', 11), JLEX_MORE);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, '2', 12), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '"', 13), JLEX_STR);
    CHECK(t, !jlex_active(&lx));
    CHECK_EQ_U64(t, jlex_text(&lx).len, 2);
    CHECK_EQ_MEM(t, jlex_text(&lx).ptr, 2, "aB", 2);
    CHECK_EQ_U64(t, jlex_off(&lx), 5);
    CHECK_EQ_I64(t, jlex_num(&lx, '1', 20), JLEX_MORE);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, '2', 21), JLEX_MORE);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, ']', 22), JLEX_NUM);   /* the ']' is not consumed */
    CHECK(t, !jlex_active(&lx));
    CHECK_EQ_U64(t, jlex_off(&lx), 20);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 2);
    CHECK_EQ_MEM(t, jlex_text(&lx).ptr, 2, "12", 2);
    jlex_lit(&lx, 't', 30);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, 'r', 31), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'u', 32), JLEX_MORE);
    CHECK(t, jlex_active(&lx));
    CHECK_EQ_I64(t, jlex_byte(&lx, 'e', 33), JLEX_TRUE);
    CHECK(t, !jlex_active(&lx));
    CHECK_EQ_U64(t, jlex_off(&lx), 30);
}

static void t_one_scanner_many_units(ctest_t *t) {
    jlex_t lx;
    jlex_res_t r;
    jlex_init(&lx, g_scr, 4, BIG);
    jlex_str(&lx, 0);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'a', 1), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'b', 2), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '"', 3), JLEX_STR);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 2);
    jlex_str(&lx, 10);                     /* a second string: its text starts afresh, the cap is for each unit */
    CHECK_EQ_I64(t, jlex_byte(&lx, 'c', 11), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'd', 12), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'e', 13), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'f', 14), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '"', 15), JLEX_STR);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 4);
    CHECK_EQ_MEM(t, jlex_text(&lx).ptr, 4, "cdef", 4);
    CHECK_EQ_U64(t, jlex_off(&lx), 10);
    r = jlex_num(&lx, '-', 20);
    CHECK_EQ_I64(t, r, JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '7', 21), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_end(&lx, 22), JLEX_NUM);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 2);
    CHECK_EQ_MEM(t, jlex_text(&lx).ptr, 2, "-7", 2);
    CHECK_EQ_U64(t, jlex_off(&lx), 20);
    jlex_lit(&lx, 'n', 30);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'u', 31), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'l', 32), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'l', 33), JLEX_NULL);
    jlex_lit(&lx, 'f', 40);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'a', 41), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'l', 42), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 's', 43), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'e', 44), JLEX_FALSE);
    CHECK_EQ_U64(t, jlex_off(&lx), 40);
    jlex_str(&lx, 50);                     /* an empty string after the others: empty text */
    CHECK_EQ_I64(t, jlex_byte(&lx, '"', 51), JLEX_STR);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 0);
    CHECK_EQ_U64(t, jlex_off(&lx), 50);
}

static void t_reinit_after_an_error(ctest_t *t) {
    jlex_t lx;
    jlex_init(&lx, g_scr, 2, BIG);
    jlex_str(&lx, 0);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'a', 1), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'b', 2), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'c', 3), JLEX_ERR);
    CHECK_EQ_I64(t, jlex_err(&lx), JLEX_E_NOMEM);
    CHECK_EQ_U64(t, jlex_off(&lx), 0);
    jlex_init(&lx, g_scr, SCR, 3);          /* new capacity and limit: the old error and limits are gone */
    CHECK(t, !jlex_active(&lx));
    jlex_str(&lx, 7);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'a', 8), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'b', 9), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'c', 10), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'd', 11), JLEX_ERR);
    CHECK_EQ_I64(t, jlex_err(&lx), JLEX_E_LIMIT);
    CHECK_EQ_U64(t, jlex_off(&lx), 7);
    jlex_init(&lx, g_scr, SCR, BIG);
    jlex_str(&lx, 0);
    CHECK_EQ_I64(t, jlex_byte(&lx, 'z', 1), JLEX_MORE);
    CHECK_EQ_I64(t, jlex_byte(&lx, '"', 2), JLEX_STR);
    CHECK_EQ_U64(t, jlex_text(&lx).len, 1);
    CHECK_EQ_MEM(t, jlex_text(&lx).ptr, 1, "z", 1);
}

static void t_text_is_the_decoded_bytes(ctest_t *t) {
    jlex_t lx;
    core_str_t s;
    static const char in[] = "a\\u0000b\\n\xc3\xa9\"";
    size_t i;
    jlex_res_t r = JLEX_MORE;
    jlex_init(&lx, g_scr, SCR, BIG);
    jlex_str(&lx, 0);
    for (i = 0; i < sizeof in - 1 && r == JLEX_MORE; i++) {
        r = jlex_byte(&lx, (unsigned char)in[i], i + 1);
    }
    CHECK_EQ_I64(t, r, JLEX_STR);
    s = jlex_text(&lx);
    CHECK_EQ_U64(t, s.len, 6);                       /* a NUL b LF C3 A9 */
    CHECK_EQ_MEM(t, s.ptr, 6, "a\0b\n\xc3\xa9", 6);
}

/* ---- the scratch bound: a text that fills the scratch exactly writes nothing at or past cap ----
 * The scratch is the caller's cap bytes; jlex may write only there. g_scr is SCR bytes, the scanner gets cap < SCR, and
 * the bytes from cap to SCR are a guard that must keep its value whatever the unit and however it ends. */

#define GUARD 0x5A
#define GMAX 12u /* the largest cap tried */

static char g_doc[2 * SCR];
static unsigned char g_want[SCR];

typedef struct {
    const char *in;  /* the last character of the string, as written */
    const char *out; /* its decoded bytes */
    size_t dec;      /* how many */
} tail_t;

static const tail_t k_tails[] = {
    {"z", "z", 1},
    {"\\n", "\n", 1},
    {"\\u0041", "A", 1},
    {"\xc3\xa9", "\xc3\xa9", 2},
    {"\\u00e9", "\xc3\xa9", 2},
    {"\xe2\x82\xac", "\xe2\x82\xac", 3},
    {"\\u20ac", "\xe2\x82\xac", 3},
    {"\xf0\x9f\x98\x80", "\xf0\x9f\x98\x80", 4},
    {"\\ud83d\\ude00", "\xf0\x9f\x98\x80", 4},
};

/* Starts the unit at g_doc[0] (offset 0), feeds g_doc[1..n) byte by byte, and ends the input if it is still open. */
static jlex_res_t feed_doc(jlex_t *lx, size_t n) {
    jlex_res_t r;
    size_t i;
    begin_unit(lx, g_doc, 0, &r);
    for (i = 1; r == JLEX_MORE && jlex_active(lx) && i < n; i++) {
        r = jlex_byte(lx, (unsigned char)g_doc[i], i);
    }
    if (r == JLEX_MORE && jlex_active(lx)) {
        r = jlex_end(lx, n);
    }
    return r;
}

static bool guard_from(size_t from) {
    size_t i;
    for (i = from; i < SCR; i++) {
        if (g_scr[i] != GUARD) return false;
    }
    return true;
}

/* g_doc = a quote, k - dec letters 'a', the tail, a quote; g_want = the k decoded bytes. Returns the doc length. */
static size_t build_str(const tail_t *tl, size_t k) {
    size_t pos = 0, i, tn = strlen(tl->in);
    g_doc[pos++] = '"';
    for (i = 0; i + tl->dec < k; i++) {
        g_doc[pos++] = 'a';
        g_want[i] = 'a';
    }
    memcpy(g_doc + pos, tl->in, tn);
    memcpy(g_want + i, tl->out, tl->dec);
    pos += tn;
    g_doc[pos++] = '"';
    return pos;
}

/* Scans g_doc[0..n) with a scratch of cap bytes: the result is want (a text of exactly cap bytes, g_want, or NOMEM)
 * and the guard after cap is untouched. */
static void check_fill(ctest_t *t, size_t n, size_t cap, size_t maxs, jlex_res_t want) {
    jlex_t lx;
    jlex_res_t r;
    memset(g_scr, GUARD, SCR);
    jlex_init(&lx, g_scr, cap, maxs);
    r = feed_doc(&lx, n);
    CHECK_EQ_I64(t, r, want);
    if (r == want && want != JLEX_ERR) {
        CHECK_EQ_U64(t, jlex_text(&lx).len, cap);
        CHECK_EQ_MEM(t, jlex_text(&lx).ptr, cap, g_want, cap);
        CHECK(t, !jlex_active(&lx));
    }
    if (r == JLEX_ERR) {
        CHECK_EQ_I64(t, jlex_err(&lx), JLEX_E_NOMEM);
        CHECK_EQ_U64(t, jlex_off(&lx), 0);
    }
    CHECK(t, guard_from(cap));
}

/* A string whose decoded text is exactly cap bytes, its last character of every kind (plain, escape, \u escape, raw
 * UTF-8 of 2 to 4 bytes, surrogate pair): accepted, with nothing written past cap; one byte less of scratch: NOMEM,
 * still nothing past it. */
static void t_string_fills_the_scratch(ctest_t *t) {
    size_t i, k, n;
    for (i = 0; i < NELEM(k_tails); i++) {
        for (k = k_tails[i].dec; k <= GMAX; k++) {
            n = build_str(&k_tails[i], k);
            check_fill(t, n, k, k, JLEX_STR);
            check_fill(t, n, k, BIG, JLEX_STR);
            check_fill(t, n, k - 1, BIG, JLEX_ERR);
            check_fill(t, n, k - 1, k, JLEX_ERR);
        }
    }
}

/* A number of exactly cap bytes, ended by a byte or by the input: accepted, nothing written past cap; one digit
 * more: NOMEM, still nothing past it. */
static void t_number_fills_the_scratch(ctest_t *t) {
    size_t i, k;
    for (k = 1; k <= GMAX; k++) {
        for (i = 0; i < k; i++) {
            g_doc[i] = (char)('1' + i % 9u);
            g_want[i] = (unsigned char)g_doc[i];
        }
        g_doc[k] = ',';
        check_fill(t, k + 1, k, BIG, JLEX_NUM);
        check_fill(t, k, k, BIG, JLEX_NUM);
        g_doc[k] = '0';
        g_doc[k + 1] = ',';
        check_fill(t, k + 2, k, BIG, JLEX_ERR);
        check_fill(t, k + 1, k, BIG, JLEX_ERR);
    }
}

CTEST_SUITE("jlex",
    {"err_codes", t_err_codes},
    {"string_basic", t_string_basic},
    {"string_simple_escapes", t_string_simple_escapes},
    {"string_unicode_escapes", t_string_unicode_escapes},
    {"string_bad_surrogates", t_string_bad_surrogates},
    {"string_controls_and_cut", t_string_controls_and_cut},
    {"string_utf8", t_string_utf8},
    {"string_limits", t_string_limits},
    {"numbers", t_numbers},
    {"literals", t_literals},
    {"more_and_active", t_more_and_active},
    {"one_scanner_many_units", t_one_scanner_many_units},
    {"reinit_after_an_error", t_reinit_after_an_error},
    {"text_is_the_decoded_bytes", t_text_is_the_decoded_bytes},
    {"string_fills_the_scratch", t_string_fills_the_scratch},
    {"number_fills_the_scratch", t_number_fills_the_scratch})
