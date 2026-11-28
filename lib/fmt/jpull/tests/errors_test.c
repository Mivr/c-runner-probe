/* Tests for jpull.h: every error code with its offset, tokens before an error, `last` semantics, sticky errors,
 * feed and init misuse. In a template a '^' marks the expected error offset (the first '^' is removed). Each template
 * is also run one byte per chunk and must produce the identical transcript. Public header only. */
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

static size_t g_cuts[512];
static char g_ref[1024];

/* Copies tmpl to dst without its first '^'; *at = index the '^' stood at. */
static size_t unmark(const char *tmpl, char *dst, size_t *at) {
    size_t i = 0, o = 0;
    *at = SIZE_MAX;
    for (; tmpl[i] != '\0'; i++) {
        if (tmpl[i] == '^' && *at == SIZE_MAX) {
            *at = o;
        } else {
            dst[o++] = tmpl[i];
        }
    }
    return o;
}

static bool ends_with_error(const char *tr, const char *want) {
    size_t tl = strlen(tr), wl = strlen(want);
    return tl >= wl && strcmp(tr + tl - wl, want) == 0 && (tl == wl || tr[tl - wl - 1] == ' ') &&
           strstr(tr, "END@") == NULL && strstr(tr, "STUCK") == NULL && strstr(tr, "FEEDFAIL") == NULL;
}

static void err_case(ctest_t *t, const char *tmpl, jpull_err_t code) {
    char buf[256], want[48];
    size_t at, n = unmark(tmpl, buf, &at), i;
    cfg_t split = {4096, NULL, g_cuts, 0};
    (void)snprintf(want, sizeof want, "E%d@%zu", (int)code, at);
    CHECK(t, at != SIZE_MAX);
    if (!ends_with_error(whole((core_str_t){buf, n}), want)) {
        CHECK_EQ_STR(t, g_tr, want);
    } else {
        CHECK(t, true);
    }
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    for (i = 0; i < n; i++) {
        g_cuts[i] = i + 1;
    }
    split.ncuts = n;                       /* one byte per chunk, then an empty last chunk */
    run((core_str_t){buf, n}, &split);
    if (strcmp(g_tr, g_ref) != 0) {
        CHECK_EQ_STR(t, g_tr, g_ref);
    } else {
        CHECK(t, true);
    }
}

static void err_all(ctest_t *t, const char *const *tmpls, size_t n, jpull_err_t code) {
    size_t i;
    for (i = 0; i < n; i++) {
        err_case(t, tmpls[i], code);
    }
}

#define ERR_ALL(t, arr, code) err_all((t), (arr), NELEM(arr), (code))

static void t_syntax_empty_and_literals(ctest_t *t) {
    static const char *const bad[] = {
        "^", " ^", "\n\t\r ^", "^\xef\xbb\xbf\x31", "^True", "^TRUE", "^Null", "^undefined", "t^", "tr^", "tru^", "f^",
        "fals^", "n^", "nu^", "nul^", "tr^x", "nul^L", "fals^x", "true^e", "null^x", "false^e", "true^1", "[tru^]",
        "[nul^]", "[fals^]", "{\"a\":nu^x}", "[true^false]", "true^true", "null ^null", "[t^ ]",
    };
    ERR_ALL(t, bad, JPULL_E_SYNTAX);
}

static void t_syntax_structure(ctest_t *t) {
    static const char *const bad[] = {
        "[^", "[1^", "[1,^", "[1,^]", "[^,1]", "[1 ^2]", "[1^}", "^]", "[1]^]", "[1]^[2]", "[[1]^", "[1,2^",
        "[\"a\"^\"b\"]", "[1,^,2]", "[[]^", "{^", "{\"a\"^", "{\"a\":^", "{\"a\":1^", "{\"a\":1,^}", "{^1:1}", "{^a:1}",
        "{^[]:1}", "{^null:1}", "{\"a\"^1}", "{\"a\":^}", "{\"a\":1 ^\"b\":2}", "{\"a\":1^]", "^}", "{}^}",
        "{\"a\"^,1}", "{\"a\":^,\"b\":1}", "{\"a\"^=1}", "{\"a\":1,\"b\"^}", "{\"a\":{^", "{ ^", "{\"a\" : ^",
    };
    ERR_ALL(t, bad, JPULL_E_SYNTAX);
}

static void t_syntax_trailing_data(ctest_t *t) {
    static const char *const bad[] = {
        "1 ^2", "\"a\"^\"b\"", "null^null", "[]^x", "{} ^x", "1 ^// c", "[1] ^/* c */", "{}^{}", "[]^[]",
        "\"a\"^b", "true^,", "1\n^x", "{}^\xc3\xa9", "[]^\x01", "null\n\n^0",
    };
    ERR_ALL(t, bad, JPULL_E_SYNTAX);
}

static void t_syntax_in_strings(ctest_t *t) {
    static const char *const bad[] = {
        "\"a^", "\"^", "[\"a^", "\"\\^x\"", "\"\\^", "\"\\u^", "\"\\u00^", "\"\\u12^zz\"", "\"\\u12^\"",
        "\"a^\x01\"", "\"a^\n\"", "\"^\t\"", "\"\\^a\"", "\"\\^'\"", "\"\\^U0041\"", "{\"a^", "{\"a\\^x\":1}",
        "{\"a^\n\":1}", "\"\\u00e^g\"", "\"\\u00E9\\^q\"",
    };
    ERR_ALL(t, bad, JPULL_E_SYNTAX);
}

static void t_number_errors(ctest_t *t) {
    static const char *const bad[] = {
        "-^", "-^x", "0^1", "-0^1", "1.^", "1.^x", "1e^", "1e+^", "1E-^x", "[1.^]", "[-^]", "{\"a\":0^1}", "0^0",
        "-^-1", "-^Infinity", "[1,-^]", "[0^9,1]", "1.^e5", "-^.5", "[0^1]", "12.^", "0.5e^", "[0e^]", "[1.5e+^,2]",
    };
    ERR_ALL(t, bad, JPULL_E_NUMBER);
}

static void t_syntax_after_number(ctest_t *t) {
    static const char *const syn[] = {
        "^.5", "^+1", "[1,^.5]", "1.5^.2", "1^x", "0^x10", "1e5^e", "^Infinity", "^NaN", "[1^a]", "1.5e5^.5",
        "{\"a\":1^b}", "-1^-", "0^-", "1^+1",
    };
    ERR_ALL(t, syn, JPULL_E_SYNTAX);
}

static void t_utf8_errors(ctest_t *t) {
    static const char *const bad[] = {
        "\"^\xc3(\"", "\"^\x80\"", "\"^\xc0\x80\"", "\"^\xc1\xbf\"", "\"^\xe0\x80\x80\"", "\"^\xed\xa0\x80\"",
        "\"^\xf4\x90\x80\x80\"", "\"^\xf8\x88\x80\x80\x80\"", "\"^\xff\"", "\"^\xc3\"", "\"^\xe2\x82\"", "\"^\xe2\x82",
        "\"^\xf0\x9f\x98", "\"ab^\xfe\"", "{\"^\xc3(\":1}", "[\"x\",\"^\xbf\"]", "\"^\xf0\x80\x80\x80\"",
        "\"^\xe2(\x82\"", "\"\xc3\xa9^\xa9\"",
    };
    ERR_ALL(t, bad, JPULL_E_UTF8);
}

static void t_lone_surrogate_escapes(ctest_t *t) {
    static const char *const bad[] = {
        "\"^\\ud800\"", "\"^\\udbff\"", "\"^\\udc00\"", "\"^\\udfff\"", "\"ab^\\udfff\"", "\"^\\ud800\\u0041\"",
        "\"^\\ud800x\"", "\"^\\ud800\\ud800\\udc00\"", "\"^\\ud800", "\"^\\ud800\\u", "\"^\\ud800\\u12", "\"^\\ud800\\uzzzz\"",
        "\"^\\ud800\\n\"", "\"\\ud83d\\ude00^\\ude00\"", "{\"^\\ud800\":1}", "\"^\\uDBFF\\uE000\"", "\"^\\uD800\\uD7FF\"",
    };
    ERR_ALL(t, bad, JPULL_E_UTF8);
}

static void t_tokens_before_the_error(ctest_t *t) {
    static const struct { const char *doc; const char *want; } rows[] = {
        {"[1,]", "[@0 N@1<1> E1@3"},
        {"{\"a\":1,}", "{@0 K@1<a> N@5<1> E1@7"},
        {"[tru]", "[@0 E1@4"},
        {"[true x]", "[@0 T@1 E1@6"},
        {"1x", "N@0<1> E1@1"},
        {"\"ab", "E1@3"},
        {"[1.]", "[@0 E6@3"},
        {"[01]", "[@0 E6@2"},
        {"{\"a\" 1}", "{@0 K@1<a> E1@5"},
        {"{\"a\":1 \"b\"}", "{@0 K@1<a> N@5<1> E1@7"},
        {"[\"a\",\"\\ud800\"]", "[@0 S@1<a> E5@6"},
        {"{\"a\":[1,2}", "{@0 K@1<a> [@5 N@6<1> N@8<2> E1@9"},
        {"[null,", "[@0 Z@1 E1@6"},
        {"[1,2] x", "[@0 N@1<1> N@3<2> ]@4 E1@6"},
    };
    size_t i;
    for (i = 0; i < NELEM(rows); i++) {
        CHECK_EQ_STR(t, whole((core_str_t){rows[i].doc, strlen(rows[i].doc)}), rows[i].want);
    }
}

static void t_error_is_sticky(ctest_t *t) {
    jpull_t p;
    jpull_tok_t a, b;
    int i;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[1,]xyz\xff"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_NUMBER);
    CHECK_EQ_I64(t, jpull_next(&p, &a), JP_ERROR);
    CHECK_EQ_I64(t, a.err, JPULL_E_SYNTAX);
    CHECK_EQ_U64(t, a.offset, 3);
    CHECK_EQ_U64(t, a.text.len, 0);
    for (i = 0; i < 3; i++) {
        CHECK_EQ_I64(t, jpull_next(&p, &b), JP_ERROR);
        CHECK_EQ_I64(t, b.kind, JP_ERROR);
        CHECK_EQ_I64(t, b.err, JPULL_E_SYNTAX);
        CHECK_EQ_U64(t, b.offset, 3);
        CHECK(t, !jpull_feed(&p, LIT("]"), true));
        CHECK(t, !jpull_feed(&p, LIT(""), false));
    }
}

static void t_last_decides_the_end(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[12 "), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);   /* complete: the space after it was seen */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK_EQ_U64(t, tok.offset, 4);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* still no error, no end */
    CHECK(t, jpull_feed(&p, LIT("]"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* complete document, but not `last` yet */
    CHECK_EQ_U64(t, tok.offset, 5);
    CHECK(t, jpull_feed(&p, LIT(""), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    CHECK_EQ_U64(t, tok.offset, 5);
}

static void t_last_ends_an_incomplete_document(ctest_t *t) {
    static const char *const bad[] = {"[1^", "{\"a\":^", "\"ab^", "tru^", "-^", "1.^", "1e^", "\"\\u00^", "[^"};
    size_t i;
    for (i = 0; i < NELEM(bad); i++) {
        jpull_t p;
        jpull_tok_t tok;
        char buf[32];
        size_t at, k, n = unmark(bad[i], buf, &at);
        CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
        CHECK(t, jpull_feed(&p, (core_str_t){buf, n}, false));
        for (k = 0; k < 16 && jpull_next(&p, &tok) != JP_NEED_MORE; k++) {
            CHECK(t, tok.kind != JP_ERROR && tok.kind != JP_END);   /* nothing is wrong yet */
        }
        CHECK(t, k < 16);
        CHECK_EQ_U64(t, tok.offset, n);
        CHECK(t, jpull_feed(&p, LIT(""), true));
        for (k = 0; k < 16 && jpull_next(&p, &tok) != JP_ERROR; k++) {
            CHECK(t, tok.kind != JP_END && tok.kind != JP_NEED_MORE);
        }
        CHECK(t, k < 16);
        CHECK_EQ_U64(t, tok.offset, at);
    }
}

static void t_number_at_the_end(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("12"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* "12" may continue */
    CHECK_EQ_U64(t, tok.offset, 2);
    CHECK(t, jpull_feed(&p, LIT("3"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT(""), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK(t, core_str_eq(tok.text, LIT("123")));
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    CHECK_EQ_U64(t, tok.offset, 3);
}

static void t_empty_input(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK_EQ_STR(t, whole((core_str_t){NULL, 0}), "E1@0");
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK(t, jpull_feed(&p, (core_str_t){NULL, 0}, false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK(t, jpull_feed(&p, LIT(" \n"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_SYNTAX);
    CHECK_EQ_U64(t, tok.offset, 2);
}

static void t_feed_misuse(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, !jpull_feed(NULL, LIT("1"), true));
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK(t, !jpull_feed(&p, (core_str_t){NULL, 3}, false));       /* NULL pointer with a length */
    CHECK(t, jpull_feed(&p, LIT("[1,"), false));
    CHECK(t, !jpull_feed(&p, LIT("2]"), false));                    /* not hungry: no jpull_next yet */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK(t, !jpull_feed(&p, LIT("2]"), false));                    /* still tokens pending */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("2]"), true));                      /* the refused calls changed nothing */
    CHECK(t, !jpull_feed(&p, LIT(""), true));                       /* after `last` */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_U64(t, tok.offset, 3);
    CHECK(t, core_str_eq(tok.text, LIT("2")));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
}

static void t_next_without_parser(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    tok.err = JPULL_OK;
    tok.offset = 7;
    CHECK_EQ_I64(t, jpull_next(NULL, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.kind, JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_ARG);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK_EQ_I64(t, jpull_next(NULL, NULL), JP_ERROR);
}

static void t_init_failures(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    jpull_limits_t bad = {JPULL_DEPTH_CAP + 1, SIZE_MAX, false}, ok = {JPULL_DEPTH_CAP, 0, false};
    CHECK(t, jpull_init(&p, NULL, 0, NULL));                 /* scratch NULL with cap 0 is fine */
    CHECK(t, jpull_init(&p, g_scratch, 4, &ok));
    CHECK(t, !jpull_init(NULL, g_scratch, 4, NULL));
    CHECK(t, !jpull_init(&p, NULL, 4, NULL));
    tok.err = JPULL_OK;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_ARG);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK(t, !jpull_feed(&p, LIT("1"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);          /* sticky */
    CHECK(t, jpull_init(&p, g_scratch, 4, NULL));            /* a good init recovers the jpull_t */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, !jpull_init(&p, g_scratch, 4, &bad));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_ARG);
    CHECK_EQ_U64(t, tok.offset, 0);
}

static void t_garbage_after_error_is_ignored(ctest_t *t) {
    CHECK_EQ_STR(t, whole(LIT("1 x \xff\xff \"\\ud800 [[[ {")), "N@0<1> E1@2");
    CHECK_EQ_STR(t, whole(LIT("[] \"unterminated")), "[@0 ]@1 E1@3");
}

CTEST_SUITE("errors",
    {"syntax_empty_and_literals", t_syntax_empty_and_literals},
    {"syntax_structure", t_syntax_structure},
    {"syntax_trailing_data", t_syntax_trailing_data},
    {"syntax_in_strings", t_syntax_in_strings},
    {"number_errors", t_number_errors},
    {"syntax_after_number", t_syntax_after_number},
    {"utf8_errors", t_utf8_errors},
    {"lone_surrogate_escapes", t_lone_surrogate_escapes},
    {"tokens_before_the_error", t_tokens_before_the_error},
    {"error_is_sticky", t_error_is_sticky},
    {"last_decides_the_end", t_last_decides_the_end},
    {"last_ends_an_incomplete_document", t_last_ends_an_incomplete_document},
    {"number_at_the_end", t_number_at_the_end},
    {"empty_input", t_empty_input},
    {"feed_misuse", t_feed_misuse},
    {"next_without_parser", t_next_without_parser},
    {"init_failures", t_init_failures},
    {"garbage_after_error_is_ignored", t_garbage_after_error_is_ignored})
