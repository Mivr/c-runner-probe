/* Tests for jpull.h limits.skip_overlong: strings, keys and numbers longer than the scratch are validated and returned
 * as `overlong` without text. Part 1: the length boundaries (cap, cap + 1, 300 000) of strings, keys and numbers,
 * cap 0, chunk independence (see skip_rules_test.c for the rest). Public header only.
 * Transcript forms: {@o }@o [@o ]@o  K@o<text> S@o<text> N@o<text>  T@o F@o Z@o  END@o  E<code>@o ; an overlong
 * token shows `<!>`. Harness problems print as INITFAIL, STUCK, FEEDFAIL, LOOP, OVF, CANARY, BADTEXT, BADFLAG. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jpull/jpull.h"

#define LIT(s) ((core_str_t){(s), sizeof(s) - 1})
#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
#define TR_CAP (1u << 12)
#define BIG ((size_t)300000)
#define CANARY 0xA5
#define SCR_LEN 64u

typedef struct {
    size_t cap;                   /* scratch capacity (at most SCR_LEN) */
    const jpull_limits_t *lim;
    size_t step;                  /* chunk size; 0: one chunk */
    size_t split;                 /* SIZE_MAX: none; else two chunks, cut here */
    const jpull_schema_t *schema; /* declared for the object number `sch_obj` (counted from 0), or NULL */
    size_t sch_obj;
} cfg_t;

static unsigned char g_scr[SCR_LEN];
static char g_tr[TR_CAP], g_big[BIG + 64];
static size_t g_n;

static const jpull_limits_t SKIP = {JPULL_MAX_DEPTH, SIZE_MAX, true};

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

static void put_text(const jpull_tok_t *tok) {
    size_t i;
    put("<");
    if (tok->overlong) {
        put("!");
    }
    for (i = 0; i < tok->text.len; i++) {
        unsigned char c = (unsigned char)tok->text.ptr[i];
        char b[8];
        if (c >= 0x20 && c <= 0x7e && c != '\\' && c != '<' && c != '>' && c != '!') {
            b[0] = (char)c;
            b[1] = '\0';
        } else {
            (void)snprintf(b, sizeof b, "\\x%02x", c);
        }
        put(b);
    }
    put(">");
}

static void render(jpull_kind_t k, const jpull_tok_t *tok, size_t cap) {
    static const char *const tag[] = {"{", "}", "[", "]", "K", "S", "N", "T", "F", "Z", "END"};
    bool text = k == JP_KEY || k == JP_STRING || k == JP_NUMBER;
    if (k == JP_ERROR) {
        put("E");
        put_u((uint64_t)tok->err);
    } else {
        put(tag[k]);
    }
    put("@");
    put_u(tok->offset);
    if (text) {
        put_text(tok);
    }
    if (tok->overlong && (!text || tok->text.ptr != NULL || tok->text.len != 0)) {
        put(" BADTEXT");
    }
    if (!tok->overlong && !text && tok->text.len != 0) {
        put(" BADTEXT");
    }
    if (tok->overlong && !text) {
        put(" BADFLAG");
    }
    if (text && !tok->overlong && tok->text.len > cap) {
        put(" BADTEXT");
    }
}

static size_t chunk_end(size_t pos, size_t len, const cfg_t *c) {
    size_t e = c->step == 0 ? len : pos + c->step;
    if (c->split != SIZE_MAX && pos < c->split) {
        e = c->split;
    }
    return e < len ? e : len;
}

static bool canary_ok(size_t cap) {
    size_t i;
    for (i = cap; i < SCR_LEN; i++) {
        if (g_scr[i] != CANARY) return false;
    }
    return true;
}

static void run(core_str_t in, const cfg_t *c) {
    jpull_t p;
    jpull_tok_t tok;
    size_t fed = 0, guard, nobj = 0;
    memset(g_scr, CANARY, SCR_LEN);
    g_n = 0;
    g_tr[0] = '\0';
    if (!jpull_init(&p, c->cap == 0 ? NULL : g_scr, c->cap, c->lim)) {
        put("INITFAIL");
        return;
    }
    for (guard = 0; guard < 3000000u; guard++) {
        jpull_kind_t k = jpull_next(&p, &tok);
        size_t end;
        if (k == JP_NEED_MORE) {
            end = chunk_end(fed, in.len, c);
            if (!jpull_feed(&p, (core_str_t){in.ptr + fed, end - fed}, end == in.len)) {
                put("FEEDFAIL");
                return;
            }
            fed = end;
            continue;
        }
        if (g_n > 0) {
            put(" ");
        }
        render(k, &tok, c->cap);
        if (k == JP_BEGIN_OBJ && c->schema != NULL && nobj++ == c->sch_obj && !jpull_schema(&p, c->schema)) {
            put(" SCHEMAFAIL");
        }
        if (k == JP_END || k == JP_ERROR) {
            if (!canary_ok(c->cap)) {
                put(" CANARY");
            }
            return;
        }
    }
    put(" LOOP");
}

static cfg_t cfg(size_t cap, const jpull_limits_t *lim) { return (cfg_t){cap, lim, 0, SIZE_MAX, NULL, 0}; }

/* The transcript of `in` must be `want` whole, byte-wise and cut at every single position. */
static void check_c(ctest_t *t, core_str_t in, cfg_t c, const char *want) {
    size_t i;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
    c.step = 1;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
    c.step = 0;
    for (i = 0; i <= in.len && in.len <= 80; i++) {
        c.split = i;
        run(in, &c);
        if (strcmp(g_tr, want) != 0) {
            CHECK_EQ_STR(t, g_tr, want);
        }
    }
}

static void check(ctest_t *t, core_str_t in, size_t cap, const jpull_limits_t *lim, const char *want) {
    check_c(t, in, cfg(cap, lim), want);
}

/* ---- boundaries: exactly cap is stored, cap + 1 is overlong ---- */

static void t_string_at_cap_and_cap_plus_1(ctest_t *t) {
    check(t, LIT("\"\""), 4, &SKIP, "S@0<> END@2");
    check(t, LIT("\"abcd\""), 4, &SKIP, "S@0<abcd> END@6");
    check(t, LIT("\"abcde\""), 4, &SKIP, "S@0<!> END@7");
    check(t, LIT("\"abcdefghijklmnopqrstuvwxyz\""), 4, &SKIP, "S@0<!> END@28");
    check(t, LIT("\"\\u00e9\\u00e9\""), 4, &SKIP, "S@0<\\xc3\\xa9\\xc3\\xa9> END@14");
    check(t, LIT("\"\\u00e9\\u00e9a\""), 4, &SKIP, "S@0<!> END@15");
    check(t, LIT("\"\\ud83d\\ude00\""), 4, &SKIP, "S@0<\\xf0\\x9f\\x98\\x80> END@14");
    check(t, LIT("\"a\\ud83d\\ude00\""), 4, &SKIP, "S@0<!> END@15");
    check(t, LIT("\"\xf0\x9f\x98\x80\""), 4, &SKIP, "S@0<\\xf0\\x9f\\x98\\x80> END@6");
    check(t, LIT("\"a\xf0\x9f\x98\x80\""), 4, &SKIP, "S@0<!> END@7");
}

static void t_multibyte_chars_straddling_the_cap(ctest_t *t) {
    check(t, LIT("\"ab\xc3\xa9\""), 4, &SKIP, "S@0<ab\\xc3\\xa9> END@6");
    check(t, LIT("\"abc\xc3\xa9\""), 4, &SKIP, "S@0<!> END@7");
    check(t, LIT("\"a\xe2\x82\xac\""), 4, &SKIP, "S@0<a\\xe2\\x82\\xac> END@6");
    check(t, LIT("\"ab\xe2\x82\xac\""), 4, &SKIP, "S@0<!> END@7");
    check(t, LIT("\"abc\\u20ac\""), 4, &SKIP, "S@0<!> END@11");
    check(t, LIT("\"abcd\xe2\x82\xac\""), 4, &SKIP, "S@0<!> END@9");
    check(t, LIT("\"abc\\n\""), 4, &SKIP, "S@0<abc\\x0a> END@7");
    check(t, LIT("\"abcd\\n\""), 4, &SKIP, "S@0<!> END@8");
    check(t, LIT("\"abc\\u0000\""), 4, &SKIP, "S@0<abc\\x00> END@11");
    check(t, LIT("\"abcd\\u0000\""), 4, &SKIP, "S@0<!> END@12");
}

static void t_key_at_cap_and_cap_plus_1(ctest_t *t) {
    check(t, LIT("{\"abcd\":1}"), 4, &SKIP, "{@0 K@1<abcd> N@8<1> }@9 END@10");
    check(t, LIT("{\"abcde\":1}"), 4, &SKIP, "{@0 K@1<!> N@9<1> }@10 END@11");
    check(t, LIT("{\"abcdefgh\":\"abcdefgh\",\"x\":\"abcd\"}"), 4, &SKIP,
          "{@0 K@1<!> S@12<!> K@23<x> S@27<abcd> }@33 END@34");
    check(t, LIT("{\"\\u00e9\\u00e9\":1,\"\\u00e9\\u00e9a\":2}"), 4, &SKIP,
          "{@0 K@1<\\xc3\\xa9\\xc3\\xa9> N@16<1> K@18<!> N@34<2> }@35 END@36");
}

static void t_number_at_cap_and_cap_plus_1(ctest_t *t) {
    check(t, LIT("1234"), 4, &SKIP, "N@0<1234> END@4");
    check(t, LIT("12345"), 4, &SKIP, "N@0<!> END@5");
    check(t, LIT("-1.5e2"), 4, &SKIP, "N@0<!> END@6");
    check(t, LIT("-1.5"), 4, &SKIP, "N@0<-1.5> END@4");
    check(t, LIT("12345 "), 4, &SKIP, "N@0<!> END@6");
    check(t, LIT("1234 "), 4, &SKIP, "N@0<1234> END@5");
    check(t, LIT("[1234,12345,1,123456789012345678901234567890]"), 4, &SKIP,
          "[@0 N@1<1234> N@6<!> N@12<1> N@14<!> ]@44 END@45");
    check(t, LIT("{\"a\":12345,\"b\":-0.5e-5}"), 4, &SKIP, "{@0 K@1<a> N@5<!> K@11<b> N@15<!> }@22 END@23");
}

static void fill_doc(core_str_t *in, const char *head, char fill, size_t n, const char *tail) {
    size_t h = strlen(head), l = strlen(tail);
    memcpy(g_big, head, h);
    memset(g_big + h, fill, n);
    memcpy(g_big + h + n, tail, l);
    *in = (core_str_t){g_big, h + n + l};
}

static void big_check(ctest_t *t, core_str_t in, const char *want) {
    cfg_t c = cfg(4, &SKIP);
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
    c.step = 4096;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
    c.step = 0;
    c.split = 4;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
    c.split = BIG;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, want);
}

static void t_very_long_tokens(ctest_t *t) {
    core_str_t in;
    char w[160];
    fill_doc(&in, "\"", 'a', BIG, "\"");
    (void)snprintf(w, sizeof w, "S@0<!> END@%zu", BIG + 2);
    big_check(t, in, w);
    fill_doc(&in, "1", '7', BIG, "");
    (void)snprintf(w, sizeof w, "N@0<!> END@%zu", BIG + 1);
    big_check(t, in, w);
    fill_doc(&in, "{\"pad\":\"", 'x', BIG, "\",\"n\":1}");
    (void)snprintf(w, sizeof w, "{@0 K@1<pad> S@7<!> K@%zu<n> N@%zu<1> }@%zu END@%zu", BIG + 10, BIG + 14, BIG + 15, BIG + 16);
    big_check(t, in, w);
    fill_doc(&in, "{\"", 'k', BIG, "\":2}");
    (void)snprintf(w, sizeof w, "{@0 K@1<!> N@%zu<2> }@%zu END@%zu", BIG + 4, BIG + 5, BIG + 6);
    big_check(t, in, w);
    fill_doc(&in, "[\"", 'k', BIG, "\",1.5,\"\"]");
    (void)snprintf(w, sizeof w, "[@0 S@1<!> N@%zu<1.5> S@%zu<> ]@%zu END@%zu", BIG + 4, BIG + 8, BIG + 10, BIG + 11);
    big_check(t, in, w);
    fill_doc(&in, "[", '9', BIG, ",\"\"]");
    (void)snprintf(w, sizeof w, "[@0 N@1<!> S@%zu<> ]@%zu END@%zu", BIG + 2, BIG + 4, BIG + 5);
    big_check(t, in, w);
}

static void t_cap_zero(ctest_t *t) {
    check(t, LIT("\"\""), 0, &SKIP, "S@0<> END@2");
    check(t, LIT("\"a\""), 0, &SKIP, "S@0<!> END@3");
    check(t, LIT("0"), 0, &SKIP, "N@0<!> END@1");
    check(t, LIT("{\"\":0}"), 0, &SKIP, "{@0 K@1<> N@4<!> }@5 END@6");
    check(t, LIT("{\"a\":\"\"}"), 0, &SKIP, "{@0 K@1<!> S@5<> }@7 END@8");
    check(t, LIT("[true,\"\\u00e9\",null,-1,false]"), 0, &SKIP, "[@0 T@1 S@6<!> Z@15 N@20<!> F@23 ]@28 END@29");
    check(t, LIT("[]"), 0, &SKIP, "[@0 ]@1 END@2");
}

static void t_cap_zero_with_null_scratch(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    jpull_limits_t lim = SKIP;
    CHECK(t, jpull_init(&p, NULL, 0, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[\"abc\",12]"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);
    CHECK(t, tok.overlong && tok.text.ptr == NULL && tok.text.len == 0 && tok.offset == 1);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK(t, tok.overlong && tok.text.ptr == NULL && tok.text.len == 0 && tok.offset == 7);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
    CHECK(t, !tok.overlong);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    CHECK(t, !tok.overlong);
}

CTEST_SUITE("skip",
    {"string_at_cap_and_cap_plus_1", t_string_at_cap_and_cap_plus_1},
    {"multibyte_chars_straddling_the_cap", t_multibyte_chars_straddling_the_cap},
    {"key_at_cap_and_cap_plus_1", t_key_at_cap_and_cap_plus_1},
    {"number_at_cap_and_cap_plus_1", t_number_at_cap_and_cap_plus_1},
    {"very_long_tokens", t_very_long_tokens},
    {"cap_zero", t_cap_zero},
    {"cap_zero_with_null_scratch", t_cap_zero_with_null_scratch})
