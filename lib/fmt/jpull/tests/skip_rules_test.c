/* Tests for jpull.h limits.skip_overlong: strings, keys and numbers longer than the scratch are validated and returned
 * as `overlong` without text. Part 2: the errors of the validation at the exact offsets, max_string, the flag off,
 * schema mode, the token after an overlong one. Public header only.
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
static char g_tr[TR_CAP], g_ref[TR_CAP];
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

/* ---- validation of what is not stored: the errors of the unflagged parse, at the same offsets ---- */

static const char *last_token(const char *tr) {
    const char *sp = strrchr(tr, ' ');
    return sp == NULL ? tr : sp + 1;
}

/* `want` is the skip transcript; the last token must also be the one the unflagged parse gives with room to spare. */
static void err_case(ctest_t *t, core_str_t in, const char *want) {
    cfg_t c = cfg(SCR_LEN, NULL);
    check(t, in, 4, &SKIP, want);
    run(in, &c);
    (void)snprintf(g_ref, sizeof g_ref, "%s", last_token(g_tr));
    CHECK_EQ_STR(t, last_token(want), g_ref);
}

static void t_string_errors_after_the_cap(ctest_t *t) {
    err_case(t, LIT("\"abcdef\xff\""), "E5@7");
    err_case(t, LIT("\"abcdef\xe2\x82\""), "E5@7");
    err_case(t, LIT("\"abcdef\xc0\x80\""), "E5@7");
    err_case(t, LIT("\"abcdef\xed\xa0\x80\""), "E5@7");
    err_case(t, LIT("\"abcdef\\q\""), "E1@8");
    err_case(t, LIT("\"abcdef\\u12G4\""), "E1@11");
    err_case(t, LIT("\"abcdef\\ud800x\""), "E5@7");
    err_case(t, LIT("\"abcdef\\udc00\""), "E5@7");
    err_case(t, LIT("\"abcdef\\ud800\\u0041\""), "E5@7");
    err_case(t, LIT("\"abcdef\\ud800\\ud800\""), "E5@7");
    err_case(t, LIT("\"abcdef\x01\""), "E1@7");
    err_case(t, LIT("\"abcdef"), "E1@7");
    err_case(t, LIT("\"abcdef\\"), "E1@8");
    err_case(t, LIT("\"abcdef\\ud800"), "E5@7");
    err_case(t, LIT("\"abcdef\xe2\x82"), "E5@7");
}

static void t_key_errors_after_the_cap(ctest_t *t) {
    err_case(t, LIT("{\"abcdef\xff\":1}"), "{@0 E5@8");
    err_case(t, LIT("{\"abcdef\\q\":1}"), "{@0 E1@9");
    err_case(t, LIT("{\"abcdef\\udc00\":1}"), "{@0 E5@8");
    err_case(t, LIT("{\"abcdef\":"), "{@0 K@1<!> E1@10");
    err_case(t, LIT("{\"abcdef\" 1}"), "{@0 K@1<!> E1@10");
}

static void t_number_errors_after_the_cap(ctest_t *t) {
    err_case(t, LIT("[12345.]"), "[@0 E6@7");
    err_case(t, LIT("[12345e+]"), "[@0 E6@8");
    err_case(t, LIT("[12345x]"), "[@0 N@1<!> E1@6");
    err_case(t, LIT("[1234567.x]"), "[@0 E6@9");
    err_case(t, LIT("[1234567.5ex]"), "[@0 E6@11");
    err_case(t, LIT("[123456789e5.]"), "[@0 N@1<!> E1@12");
    err_case(t, LIT("12345."), "E6@6");
    err_case(t, LIT("123456e"), "E6@7");
    err_case(t, LIT("123456e-"), "E6@8");
    err_case(t, LIT("[0123456]"), "[@0 E6@2");
    err_case(t, LIT("[-]"), "[@0 E6@2");
    err_case(t, LIT("-12345"), "N@0<!> END@6");
    err_case(t, LIT("{\"a\":1234567.}"), "{@0 K@1<a> E6@13");
}

/* ---- max_string ---- */

static void t_max_string_with_skip_overlong(ctest_t *t) {
    static const jpull_limits_t m8 = {JPULL_MAX_DEPTH, 8, true}, m4 = {JPULL_MAX_DEPTH, 4, true},
                                m3 = {JPULL_MAX_DEPTH, 3, true}, m0 = {JPULL_MAX_DEPTH, 0, true};
    check(t, LIT("\"abcdefgh\""), 4, &m8, "S@0<!> END@10");
    check(t, LIT("\"abcdefghi\""), 4, &m8, "E3@0");
    check(t, LIT("\"\\u00e9\\u00e9\\u00e9\\u00e9\""), 4, &m8, "S@0<!> END@26");
    check(t, LIT("\"\\u00e9\\u00e9\\u00e9\\u00e9\\u00e9\""), 4, &m8, "E3@0");
    check(t, LIT("\"abcdefghi\\q\""), 4, &m8, "E3@0");
    check(t, LIT("\"abcdefgh\\q\""), 4, &m8, "E1@10");
    check(t, LIT("\"abcdefghi"), 4, &m8, "E3@0");
    check(t, LIT("{\"abcdefghi\":1}"), 4, &m8, "{@0 E3@1");
    check(t, LIT("{\"abcdefgh\":1}"), 4, &m8, "{@0 K@1<!> N@12<1> }@13 END@14");
    check(t, LIT("[123456789012345]"), 4, &m8, "[@0 N@1<!> ]@16 END@17");
    check(t, LIT("\"abc\""), 4, &m3, "S@0<abc> END@5");
    check(t, LIT("\"abcd\""), 4, &m3, "E3@0");
    check(t, LIT("\"abcd\""), 4, &m4, "S@0<abcd> END@6");
    check(t, LIT("\"abcde\""), 4, &m4, "E3@0");
    check(t, LIT("\"abcd\""), 2, &m4, "S@0<!> END@6");
    check(t, LIT("\"abcde\""), 2, &m4, "E3@0");
    check(t, LIT("\"\\ud83d\\ude00\""), 2, &m4, "S@0<!> END@14");
    check(t, LIT("\"a\\ud83d\\ude00\""), 2, &m4, "E3@0");
    check(t, LIT("\"\\u00e9\\u00e9\\q\""), 4, &m4, "E1@14");
    check(t, LIT("\"\\u00e9\\u00e9a\\q\""), 4, &m4, "E3@0");
    check(t, LIT("\"\""), 4, &m0, "S@0<> END@2");
    check(t, LIT("\"a\""), 4, &m0, "E3@0");
    check(t, LIT("{\"\":\"\"}"), 0, &m0, "{@0 K@1<> S@4<> }@6 END@7");
}

static void t_flag_off_is_unchanged(ctest_t *t) {
    static const jpull_limits_t off = {JPULL_MAX_DEPTH, SIZE_MAX, false};
    jpull_limits_t d = jpull_limits_default();
    CHECK(t, !d.skip_overlong && d.max_depth == JPULL_MAX_DEPTH && d.max_string == SIZE_MAX);
    check(t, LIT("\"abcd\""), 4, NULL, "S@0<abcd> END@6");
    check(t, LIT("\"abcde\""), 4, NULL, "E4@0");
    check(t, LIT("\"abcde\""), 4, &off, "E4@0");
    check(t, LIT("{\"abcde\":1}"), 4, &off, "{@0 E4@1");
    check(t, LIT("12345"), 4, &off, "E4@0");
    check(t, LIT("[1234,\"abcd\"]"), 4, &off, "[@0 N@1<1234> S@6<abcd> ]@12 END@13");
    check(t, LIT("\"a\""), 0, &off, "E4@0");
}

/* ---- schema mode ---- */

static void sch_case(ctest_t *t, core_str_t in, const jpull_schema_t *sc, size_t obj, size_t cap, const char *want) {
    cfg_t c = cfg(cap, &SKIP);
    c.schema = sc;
    c.sch_obj = obj;
    check_c(t, in, c, want);
}

static void t_schema_overlong_key_is_undeclared(ctest_t *t) {
    static const core_str_t abc[] = {{"a", 1}, {"bc", 2}}, empty[] = {{"", 0}};
    static const jpull_schema_t s_abc = {abc, 2}, s_empty = {empty, 1};
    sch_case(t, LIT("{\"a\":1,\"abcde\":2}"), &s_abc, 0, 4, "{@0 K@1<a> N@5<1> E8@7");
    sch_case(t, LIT("{\"abcde\":1}"), &s_abc, 0, 4, "{@0 E8@1");
    sch_case(t, LIT("{\"bc\":1,\"a\":2}"), &s_abc, 0, 4, "{@0 K@1<bc> N@6<1> K@8<a> N@12<2> }@13 END@14");
    sch_case(t, LIT("{\"a\":1,\"a\":2}"), &s_abc, 0, 4, "{@0 K@1<a> N@5<1> E1@7");
    sch_case(t, LIT("{\"\":1}"), &s_empty, 0, 4, "{@0 K@1<> N@4<1> }@5 END@6");
    sch_case(t, LIT("{\"abcde\":1}"), &s_empty, 0, 4, "{@0 E8@1");
    sch_case(t, LIT("{\"a\":1}"), &s_empty, 0, 0, "{@0 E8@1");
    sch_case(t, LIT("{\"\":12345}"), &s_empty, 0, 0, "{@0 K@1<> N@4<!> }@9 END@10");
    sch_case(t, LIT("[{\"abcde\":1},{\"abcde\":1}]"), &s_abc, 1, 4,
             "[@0 {@1 K@2<!> N@10<1> }@11 {@13 E8@14");
    sch_case(t, LIT("{\"abcde\":1,\"abcde\":2}"), NULL, 0, 4, "{@0 K@1<!> N@9<1> K@11<!> N@19<2> }@20 END@21");
}

static void t_schema_refuses_keys_longer_than_the_cap(ctest_t *t) {
    static const core_str_t k4[] = {{"abcd", 4}}, k5[] = {{"ab", 2}, {"abcde", 5}}, e[] = {{"", 0}}, a[] = {{"a", 1}};
    static const jpull_schema_t s4 = {k4, 1}, s5 = {k5, 2}, s_e = {e, 1}, s_a = {a, 1};
    jpull_limits_t lim = SKIP;
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scr, 4, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{\"ab\":1}"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, !jpull_schema(&p, &s5));          /* refused, nothing changed: a valid declaration still works */
    CHECK(t, jpull_schema(&p, &s4));
    CHECK(t, !jpull_schema(&p, &s4));          /* a second declaration is refused as before */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_KEY);
    CHECK_EQ_U64(t, tok.offset, 1);
    CHECK(t, jpull_init(&p, g_scr, 0, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{}"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, !jpull_schema(&p, &s_a));
    CHECK(t, jpull_schema(&p, &s_e));
    lim.skip_overlong = false;                 /* without the flag the cap does not limit the declaration */
    CHECK(t, jpull_init(&p, g_scr, 4, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{}"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, jpull_schema(&p, &s5));
}

/* Four schemas open at once fill every slot; once they are closed, a container with no schema must not see them. */
static void t_closed_schemas_leave_nothing_behind(ctest_t *t) {
    static const core_str_t ka[] = {{"a", 1}}, kb[] = {{"b", 1}}, kc[] = {{"c", 1}}, kd[] = {{"d", 1}, {"e", 1}};
    static const jpull_schema_t sc[] = {{ka, 1}, {kb, 1}, {kc, 1}, {kd, 2}};
    jpull_t p;
    jpull_tok_t tok;
    size_t nobj = 0, keys = 0;
    jpull_kind_t k;
    CHECK(t, jpull_init(&p, g_scr, 4, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[{\"a\":{\"b\":{\"c\":{\"d\":1}}}},{\"z\":1,\"z\":2}]"), true));
    do {
        k = jpull_next(&p, &tok);
        keys += k == JP_KEY;
        if (k == JP_BEGIN_OBJ && nobj < NELEM(sc)) {
            CHECK(t, jpull_schema(&p, &sc[nobj]));
        }
        nobj += k == JP_BEGIN_OBJ;
    } while (k != JP_END && k != JP_ERROR);
    CHECK_EQ_I64(t, k, JP_END);                /* the last object has no schema: its repeated "z" is accepted */
    CHECK_EQ_U64(t, keys, 6);
}

/* ---- the tokens around an overlong one ---- */

static void t_token_after_an_overlong_one(ctest_t *t) {
    check(t, LIT("[\"abcdefgh\",\"xy\",12345678,\"zzzz\",9,{\"abcdefg\":\"v\"}]"), 4, &SKIP,
          "[@0 S@1<!> S@12<xy> N@17<!> S@26<zzzz> N@33<9> {@35 K@36<!> S@46<v> }@49 ]@50 END@51");
    check(t, LIT("[true,\"abcdefgh\",false,null,12345,true]"), 4, &SKIP,
          "[@0 T@1 S@6<!> F@17 Z@23 N@28<!> T@34 ]@38 END@39");
}

static void t_text_points_into_the_scratch_and_the_flag_is_reset(ctest_t *t) {
    jpull_limits_t lim = SKIP;
    jpull_t p;
    jpull_tok_t tok;
    memset(g_scr, CANARY, SCR_LEN);
    CHECK(t, jpull_init(&p, g_scr, 4, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[\"abcdefgh\",\"xy\",1"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);
    CHECK(t, tok.overlong);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);
    CHECK(t, !tok.overlong && tok.text.ptr == (const char *)g_scr && tok.text.len == 2);
    CHECK(t, memcmp(g_scr, "xy", 2) == 0 && canary_ok(4));
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, !tok.overlong);
    CHECK(t, jpull_feed(&p, LIT("2345678]"), true));
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK(t, tok.overlong && tok.text.ptr == NULL && tok.text.len == 0 && tok.offset == 17);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
    CHECK(t, !tok.overlong);
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    CHECK(t, !tok.overlong);
    CHECK(t, canary_ok(4));
}

static void t_error_and_null_parser_tokens_are_not_overlong(ctest_t *t) {
    jpull_limits_t lim = SKIP;
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scr, 2, &lim));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[\"abcdef\" 1"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);
    CHECK(t, tok.overlong);
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK(t, !tok.overlong && tok.err == JPULL_E_SYNTAX);
    tok.overlong = true;
    CHECK_EQ_I64(t, jpull_next(NULL, &tok), JP_ERROR);
    CHECK(t, !tok.overlong && tok.err == JPULL_E_ARG);
    CHECK(t, sizeof(jpull_t) <= 256);
}

CTEST_SUITE("skip_rules",
    {"string_errors_after_the_cap", t_string_errors_after_the_cap},
    {"key_errors_after_the_cap", t_key_errors_after_the_cap},
    {"number_errors_after_the_cap", t_number_errors_after_the_cap},
    {"max_string_with_skip_overlong", t_max_string_with_skip_overlong},
    {"flag_off_is_unchanged", t_flag_off_is_unchanged},
    {"schema_overlong_key_is_undeclared", t_schema_overlong_key_is_undeclared},
    {"schema_refuses_keys_longer_than_the_cap", t_schema_refuses_keys_longer_than_the_cap},
    {"closed_schemas_leave_nothing_behind", t_closed_schemas_leave_nothing_behind},
    {"token_after_an_overlong_one", t_token_after_an_overlong_one},
    {"text_points_into_the_scratch_and_the_flag_is_reset", t_text_points_into_the_scratch_and_the_flag_is_reset},
    {"error_and_null_parser_tokens_are_not_overlong", t_error_and_null_parser_tokens_are_not_overlong})
