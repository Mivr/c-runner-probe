/* Tests for jpull.h: token streams for a table of documents, the shape of every token, the init and the
 * limits-default contract. Public header only. Transcript forms are described at run(). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jpull/jpull.h"

#define LIT(s) ((core_str_t){(s), sizeof(s) - 1})
#define NELEM(a) (sizeof(a) / sizeof((a)[0]))

/* ---- transcript driver: runs one document through jpull in the chunks given and renders every token ----
 * Token forms (space separated): {@o }@o [@o ]@o  K@o<text> S@o<text> N@o<text>  T@o F@o Z@o  END@o  E<code>@o
 * Text bytes outside 0x20..0x7e and the characters \ < > are written as \xHH. Harness problems print as
 * INITFAIL, STUCK (NEED_MORE with nothing left to feed), FEEDFAIL, KINDMISMATCH, ERRMISMATCH, LOOP, OVF. */
#define TR_CAP (1u << 16)
typedef struct {
    size_t cap;              /* scratch capacity */
    const jpull_limits_t *lim;
    const size_t *cuts;      /* ascending chunk boundaries; the remainder after the last cut is the last chunk */
    size_t ncuts;
} cfg_t;

static unsigned char g_scratch[1u << 16];
static char g_tr[TR_CAP];
static size_t g_n;

static void put(const char *s) {
    size_t l = strlen(s);
    if (g_n + l + 1 >= TR_CAP) {
        g_n = TR_CAP - 5;
        s = "OVF";
        l = 3;
    }
    memcpy(g_tr + g_n, s, l + 1);
    g_n += l;
}

static void put_u(uint64_t v) {
    char b[24];
    (void)snprintf(b, sizeof b, "%llu", (unsigned long long)v);
    put(b);
}

static void put_text(core_str_t s) {
    size_t i;
    put("<");
    for (i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        char b[8];
        if (c >= 0x20 && c <= 0x7e && c != '\\' && c != '<' && c != '>') {
            b[0] = (char)c;
            b[1] = '\0';
        } else {
            (void)snprintf(b, sizeof b, "\\x%02x", c);
        }
        put(b);
    }
    put(">");
}

static void render(jpull_kind_t k, const jpull_tok_t *tok) {
    static const char *const tag[] = {"{", "}", "[", "]", "K", "S", "N", "T", "F", "Z", "END"};
    if (tok->kind != k) {
        put("KINDMISMATCH ");
    }
    if ((k == JP_ERROR) != (tok->err != JPULL_OK)) {
        put("ERRMISMATCH ");
    }
    if (k == JP_ERROR) {
        put("E");
        put_u((uint64_t)tok->err);
    } else {
        put(tag[k]);
    }
    put("@");
    put_u(tok->offset);
    if (k == JP_KEY || k == JP_STRING || k == JP_NUMBER) {
        put_text(tok->text);
    } else if (tok->text.len != 0) {
        put("TEXTMISMATCH");
    }
}

static bool feed_next(jpull_t *p, core_str_t in, const cfg_t *c, size_t *ci, size_t *fed) {
    size_t end = *ci < c->ncuts ? c->cuts[*ci] : in.len;
    bool last = *ci >= c->ncuts;
    if (end > in.len) {
        end = in.len;
    }
    if (end < *fed) {
        end = *fed;
    }
    core_str_t ch = {in.ptr, end - *fed};
    if (ch.len > 0) {
        ch.ptr += *fed;
    }
    if (!jpull_feed(p, ch, last)) {
        put("FEEDFAIL");
        return false;
    }
    *fed = end;
    (*ci)++;
    return true;
}

static void run(core_str_t in, const cfg_t *c) {
    jpull_t p;
    jpull_tok_t tok;
    size_t ci = 0, fed = 0, guard;
    g_n = 0;
    g_tr[0] = '\0';
    if (!jpull_init(&p, g_scratch, c->cap, c->lim)) {
        put("INITFAIL");
        return;
    }
    for (guard = 0; guard < 200000u; guard++) {
        jpull_kind_t k = jpull_next(&p, &tok);
        if (k == JP_NEED_MORE) {
            if (ci > c->ncuts) {
                put("STUCK");
                return;
            }
            if (!feed_next(&p, in, c, &ci, &fed)) {
                return;
            }
            continue;
        }
        if (g_n > 0) {
            put(" ");
        }
        render(k, &tok);
        if (k == JP_END || k == JP_ERROR) {
            return;
        }
    }
    put(" LOOP");
}

/* Whole document in one chunk, scratch 4096, default limits. */
static const cfg_t CFG_WHOLE = {4096, NULL, NULL, 0};

static const char *whole(core_str_t in) {
    run(in, &CFG_WHOLE);
    return g_tr;
}

typedef struct {
    core_str_t in;
    const char *want;
} row_t;

#define ROW(doc, want) {LIT(doc), want}

static void check_rows(ctest_t *t, const row_t *rows, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        CHECK_EQ_STR(t, whole(rows[i].in), rows[i].want);
    }
}

static void t_scalar_roots(ctest_t *t) {
    static const row_t rows[] = {
        ROW("1", "N@0<1> END@1"),
        ROW("\"x\"", "S@0<x> END@3"),
        ROW("true", "T@0 END@4"),
        ROW("false", "F@0 END@5"),
        ROW("null", "Z@0 END@4"),
        ROW("-0", "N@0<-0> END@2"),
        ROW(" \t\n\r7 \r\n", "N@4<7> END@8"),
        ROW(" \"a\" ", "S@1<a> END@5"),
        ROW("12 ", "N@0<12> END@3"),
        ROW("\"\"", "S@0<> END@2"),
    };
    check_rows(t, rows, NELEM(rows));
}

static void t_containers(ctest_t *t) {
    static const row_t rows[] = {
        ROW("[]", "[@0 ]@1 END@2"),
        ROW("{}", "{@0 }@1 END@2"),
        ROW("[1,2]", "[@0 N@1<1> N@3<2> ]@4 END@5"),
        ROW("[ 1 , \"a\" ]", "[@0 N@2<1> S@6<a> ]@10 END@11"),
        ROW("{\"a\":1}", "{@0 K@1<a> N@5<1> }@6 END@7"),
        ROW("{\"a\":[true,false,null],\"b\":{}}",
            "{@0 K@1<a> [@5 T@6 F@11 Z@17 ]@21 K@23<b> {@27 }@28 }@29 END@30"),
        ROW("[[[]]]", "[@0 [@1 [@2 ]@3 ]@4 ]@5 END@6"),
        ROW("{\"\":\"\"}", "{@0 K@1<> S@4<> }@6 END@7"),
        ROW("{ \"a\" : [ 1 , 2 ] }", "{@0 K@2<a> [@8 N@10<1> N@14<2> ]@16 }@18 END@19"),
        ROW("[{\"a\":1},{\"a\":2}]", "[@0 {@1 K@2<a> N@6<1> }@7 {@9 K@10<a> N@14<2> }@15 ]@16 END@17"),
        ROW("{\"k\":\"k\"}", "{@0 K@1<k> S@5<k> }@8 END@9"),
        ROW("[true,false]", "[@0 T@1 F@6 ]@11 END@12"),
        ROW("[null]", "[@0 Z@1 ]@5 END@6"),
        ROW("{\"a\":1,\"a\":2}", "{@0 K@1<a> N@5<1> K@7<a> N@11<2> }@12 END@13"), /* no schema: not detected */
    };
    check_rows(t, rows, NELEM(rows));
}

static void t_string_decoding(ctest_t *t) {
    static const row_t rows[] = {
        ROW("\"a\\nb\"", "S@0<a\\x0ab> END@6"),
        ROW("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", "S@0<\"\\x5c/\\x08\\x0c\\x0a\\x0d\\x09> END@18"),
        ROW("\"\\u00e9\\u00E9\"", "S@0<\\xc3\\xa9\\xc3\\xa9> END@14"),
        ROW("\"\\u0041\"", "S@0<A> END@8"),
        ROW("\"\\u0000x\"", "S@0<\\x00x> END@9"),
        ROW("\"\\ud83d\\ude00\"", "S@0<\\xf0\\x9f\\x98\\x80> END@14"),
        ROW("\"\\uD83D\\uDE00\"", "S@0<\\xf0\\x9f\\x98\\x80> END@14"),
        ROW("\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\"", "S@0<\\xc3\\xa9\\xe2\\x82\\xac\\xf0\\x9f\\x98\\x80> END@11"),
        ROW("\"\x7f\"", "S@0<\\x7f> END@3"),
        ROW("\"\\u007f\\u0080\\u07ff\\u0800\\uffff\"",
            "S@0<\\x7f\\xc2\\x80\\xdf\\xbf\\xe0\\xa0\\x80\\xef\\xbf\\xbf> END@32"),
        ROW("{\"a\\u0062\":1}", "{@0 K@1<ab> N@11<1> }@12 END@13"),
        ROW("\"<a>\"", "S@0<\\x3ca\\x3e> END@5"),
    };
    check_rows(t, rows, NELEM(rows));
}

static void t_number_text_verbatim(ctest_t *t) {
    static const row_t rows[] = {
        ROW("[-0,1.50,1E+2,0.5e-3,-12,0e0,10]",
            "[@0 N@1<-0> N@4<1.50> N@9<1E+2> N@14<0.5e-3> N@21<-12> N@25<0e0> N@29<10> ]@31 END@32"),
        ROW("12345678901234567890123456789012345678901234567890", "N@0<12345678901234567890123456789012345678901234567890> END@50"),
        ROW("[1e5,1E-5,-1.5E+10,0.0,100]", "[@0 N@1<1e5> N@5<1E-5> N@10<-1.5E+10> N@19<0.0> N@23<100> ]@26 END@27"),
        ROW("{\"a\":-1}", "{@0 K@1<a> N@5<-1> }@7 END@8"),
        ROW("[1,-2 ]", "[@0 N@1<1> N@3<-2> ]@6 END@7"),
    };
    check_rows(t, rows, NELEM(rows));
}

static void t_token_fields(ctest_t *t) {
    static const jpull_kind_t want[] = {JP_BEGIN_OBJ, JP_KEY, JP_BEGIN_ARR, JP_STRING, JP_NUMBER, JP_TRUE, JP_FALSE,
                                        JP_NULL, JP_END_ARR, JP_END_OBJ, JP_END};
    static const uint64_t off[] = {0, 1, 5, 6, 10, 16, 21, 27, 31, 32, 33};
    core_str_t in = LIT("{\"k\":[\"s\",-12.5,true,false,null]}");
    jpull_t p;
    jpull_tok_t tok;
    size_t i;
    CHECK(t, jpull_init(&p, g_scratch, 64, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, in, true));
    for (i = 0; i < NELEM(want); i++) {
        tok.err = JPULL_E_ARG;
        tok.text = LIT("zz");
        CHECK_EQ_I64(t, jpull_next(&p, &tok), want[i]);
        CHECK_EQ_I64(t, tok.kind, want[i]);
        CHECK_EQ_I64(t, tok.err, JPULL_OK);
        CHECK_EQ_U64(t, tok.offset, i == NELEM(want) - 1 ? in.len : off[i]);
        if (want[i] == JP_KEY || want[i] == JP_STRING || want[i] == JP_NUMBER) {
            CHECK(t, tok.text.len >= 1);
        } else {
            CHECK_EQ_U64(t, tok.text.len, 0);
        }
    }
}

static void t_end_is_sticky(ctest_t *t) {
    jpull_t p;
    jpull_tok_t a, b;
    int i;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[] "), true));
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_END_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_END);
    for (i = 0; i < 3; i++) {
        CHECK_EQ_I64(t, jpull_next(&p, &b), JP_END);
        CHECK_EQ_I64(t, b.kind, JP_END);
        CHECK_EQ_U64(t, b.offset, a.offset);
        CHECK_EQ_U64(t, b.offset, 3);
        CHECK_EQ_I64(t, b.err, JPULL_OK);
        CHECK(t, !jpull_feed(&p, LIT("x"), true));
        CHECK(t, !jpull_feed(&p, LIT(""), false));
    }
}

static void t_null_token_pointer(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, NULL), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[12]"), true));
    CHECK_EQ_I64(t, jpull_next(&p, NULL), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_U64(t, tok.offset, 1);
    CHECK(t, core_str_eq(tok.text, LIT("12")));
    CHECK_EQ_I64(t, jpull_next(&p, NULL), JP_END_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, NULL), JP_END);
}

static void t_need_more_before_input(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    int i;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    for (i = 0; i < 3; i++) {
        tok.offset = 99;
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
        CHECK_EQ_I64(t, tok.kind, JP_NEED_MORE);
        CHECK_EQ_U64(t, tok.offset, 0);
        CHECK_EQ_I64(t, tok.err, JPULL_OK);
        CHECK_EQ_U64(t, tok.text.len, 0);
    }
}

static void t_reinit_restarts(ctest_t *t) {
    static const char *const want = "[@0 N@1<1> ]@2 END@3";
    jpull_t p;
    jpull_tok_t tok;
    size_t i;
    CHECK_EQ_STR(t, whole(LIT("[1]")), want);
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{\"a"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));      /* abandon the parse half way and start over */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK(t, jpull_feed(&p, LIT("[1]"), true));
    for (i = 0; i < 3; i++) {
        CHECK(t, jpull_next(&p, &tok) != JP_NEED_MORE);
    }
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    CHECK_EQ_U64(t, tok.offset, 3);
}

static void t_state_size_and_defaults(ctest_t *t) {
    jpull_limits_t d = jpull_limits_default();
    jpull_t p;
    CHECK(t, sizeof(jpull_t) <= 256);
    CHECK_EQ_U64(t, d.max_depth, JPULL_MAX_DEPTH);
    CHECK_EQ_U64(t, d.max_string, SIZE_MAX);
    CHECK_EQ_U64(t, JPULL_MAX_DEPTH, 64);
    CHECK(t, jpull_init(&p, g_scratch, sizeof g_scratch, &d));
    CHECK(t, jpull_init(&p, g_scratch, sizeof g_scratch, NULL));
}

static void t_feed_arguments(ctest_t *t) {
    static const size_t lens[] = {1, 2, 100};
    size_t i;
    for (i = 0; i < NELEM(lens); i++) {
        jpull_t p;
        jpull_tok_t tok;
        CHECK(t, jpull_init(&p, g_scratch, 8, NULL));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
        CHECK(t, !jpull_feed(&p, (core_str_t){NULL, lens[i]}, false));
        CHECK(t, !jpull_feed(&p, (core_str_t){NULL, lens[i]}, true));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* unchanged: still hungry, nothing consumed */
        CHECK_EQ_U64(t, tok.offset, 0);
        CHECK(t, jpull_feed(&p, LIT("7"), true));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
        CHECK_EQ_U64(t, tok.offset, 0);
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
        CHECK_EQ_U64(t, tok.offset, 1);
    }
}

static void t_next_on_null_parser_fills_the_token(ctest_t *t) {
    jpull_tok_t tok;
    jpull_t p;
    CHECK(t, jpull_init(&p, g_scratch, 8, NULL));
    tok.kind = JP_TRUE;
    tok.text = LIT("garbage");
    tok.offset = 99;
    tok.err = JPULL_E_KEY;
    CHECK_EQ_I64(t, jpull_next(NULL, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.kind, JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_ARG);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK_EQ_U64(t, tok.text.len, 0);
}

CTEST_SUITE("tokens",
    {"scalar_roots", t_scalar_roots},
    {"containers", t_containers},
    {"string_decoding", t_string_decoding},
    {"number_text_verbatim", t_number_text_verbatim},
    {"token_fields", t_token_fields},
    {"end_is_sticky", t_end_is_sticky},
    {"null_token_pointer", t_null_token_pointer},
    {"need_more_before_input", t_need_more_before_input},
    {"reinit_restarts", t_reinit_restarts},
    {"state_size_and_defaults", t_state_size_and_defaults},
    {"feed_arguments", t_feed_arguments},
    {"next_on_null_parser_fills_the_token", t_next_on_null_parser_fills_the_token})
