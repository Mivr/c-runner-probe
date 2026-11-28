/* Tests for jpull.h: the depth limit at N and N + 1, max_string, scratch capacity (NOMEM) for strings, keys and
 * numbers at N and N + 1, and their precedence. Every case is also run one byte per chunk. Public header only. */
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

static size_t g_cuts[1024];
static char g_doc[1024];
static char g_ref[TR_CAP];

static bool ends_with(const char *tr, const char *tail) {
    size_t tl = strlen(tr), wl = strlen(tail);
    return tl >= wl && strcmp(tr + tl - wl, tail) == 0 && (tl == wl || tr[tl - wl - 1] == ' ');
}

/* Runs `in` whole and byte-wise; both transcripts must be equal and must end with `tail`. */
static void expect_tail(ctest_t *t, core_str_t in, size_t cap, const jpull_limits_t *lim, const char *tail) {
    cfg_t c = {cap, lim, g_cuts, 0};
    size_t i;
    run(in, &c);
    if (!ends_with(g_tr, tail) || strstr(g_tr, "STUCK") != NULL || strstr(g_tr, "INITFAIL") != NULL) {
        CHECK_EQ_STR(t, g_tr, tail);
    } else {
        CHECK(t, true);
    }
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    for (i = 0; i < in.len && i < 1024; i++) {
        g_cuts[i] = i + 1;
    }
    c.ncuts = in.len < 1024 ? in.len : 1024;
    run(in, &c);
    if (strcmp(g_ref, g_tr) != 0) {
        CHECK_EQ_STR(t, g_tr, g_ref);
    } else {
        CHECK(t, true);
    }
}

static void expect_ok(ctest_t *t, core_str_t in, size_t cap, const jpull_limits_t *lim) {
    char tail[32];
    (void)snprintf(tail, sizeof tail, "END@%zu", in.len);
    expect_tail(t, in, cap, lim, tail);
}

static void expect_err(ctest_t *t, core_str_t in, size_t cap, const jpull_limits_t *lim, jpull_err_t e, size_t off) {
    char tail[32];
    (void)snprintf(tail, sizeof tail, "E%d@%zu", (int)e, off);
    expect_tail(t, in, cap, lim, tail);
}

/* ---- depth ---- */

static size_t nest_arrays(size_t d) {
    size_t i;
    for (i = 0; i < d; i++) {
        g_doc[i] = '[';
        g_doc[d + i] = ']';
    }
    return 2 * d;
}

static size_t nest_objects(size_t d) {
    size_t i, n = 0;
    for (i = 0; i < d; i++) {
        memcpy(g_doc + n, "{\"a\":", 5);
        n += 5;
    }
    g_doc[n++] = '1';
    for (i = 0; i < d; i++) {
        g_doc[n++] = '}';
    }
    return n;
}

static void t_depth_at_n_and_n_plus_1(ctest_t *t) {
    static const size_t maxes[] = {0, 1, 2, 3, 10, 31, 32, 33, 63, 64, 65, 127, 128};
    size_t i;
    for (i = 0; i < NELEM(maxes); i++) {
        jpull_limits_t lim = {maxes[i], SIZE_MAX, false};
        size_t d = maxes[i], n;
        if (d > 0) {
            n = nest_arrays(d);
            expect_ok(t, (core_str_t){g_doc, n}, 16, &lim);
            n = nest_objects(d);
            expect_ok(t, (core_str_t){g_doc, n}, 16, &lim);
        }
        n = nest_arrays(d + 1);
        expect_err(t, (core_str_t){g_doc, n}, 16, &lim, JPULL_E_DEPTH, d);
        n = nest_objects(d + 1);
        expect_err(t, (core_str_t){g_doc, n}, 16, &lim, JPULL_E_DEPTH, d * 5);
    }
}

static void t_depth_zero_is_scalars_only(ctest_t *t) {
    jpull_limits_t lim = {0, SIZE_MAX, false};
    expect_ok(t, LIT("1"), 8, &lim);
    expect_ok(t, LIT(" \"abc\" "), 8, &lim);
    expect_ok(t, LIT("null"), 8, &lim);
    expect_err(t, LIT("[]"), 8, &lim, JPULL_E_DEPTH, 0);
    expect_err(t, LIT("{}"), 8, &lim, JPULL_E_DEPTH, 0);
    expect_err(t, LIT("  [1]"), 8, &lim, JPULL_E_DEPTH, 2);
}

static void t_default_depth_is_the_maximum(ctest_t *t) {
    size_t n = nest_arrays(JPULL_MAX_DEPTH);
    expect_ok(t, (core_str_t){g_doc, n}, 16, NULL);
    n = nest_arrays(JPULL_MAX_DEPTH + 1);
    expect_err(t, (core_str_t){g_doc, n}, 16, NULL, JPULL_E_DEPTH, JPULL_MAX_DEPTH);
}

static void t_depth_siblings_reuse_levels(ctest_t *t) {
    jpull_limits_t lim = {2, SIZE_MAX, false};
    expect_ok(t, LIT("[[1],[2],[]]"), 16, &lim);
    expect_ok(t, LIT("{\"a\":[1],\"b\":{\"c\":2},\"d\":[]}"), 16, &lim);
    expect_ok(t, LIT("[{},{},[],{\"a\":1}]"), 16, &lim);
    expect_err(t, LIT("[[1],[2],[[]]]"), 16, &lim, JPULL_E_DEPTH, 10);
    expect_err(t, LIT("{\"a\":[{}]}"), 16, &lim, JPULL_E_DEPTH, 6);
}

/* Alternating array/object nesting, depth 64; the closer of level `bad` (1 = outermost) is the wrong kind. */
static size_t alt_doc(size_t bad, size_t *bad_off) {
    size_t lvl, n = 0;
    for (lvl = 1; lvl <= 64; lvl++) {
        if (lvl % 2 == 1) {
            g_doc[n++] = '[';
        } else {
            memcpy(g_doc + n, "{\"k\":", 5);
            n += 5;
        }
    }
    g_doc[n++] = '1';
    for (lvl = 64; lvl >= 1; lvl--) {
        char right = lvl % 2 == 1 ? ']' : '}';
        if (lvl == bad) {
            *bad_off = n;
            right = right == ']' ? '}' : ']';
        }
        g_doc[n++] = right;
    }
    return n;
}

static void t_container_kinds_are_tracked_at_every_level(ctest_t *t) {
    static const size_t bads[] = {1, 2, 31, 32, 33, 34, 35, 62, 63, 64};
    size_t i, off = 0, n = alt_doc(0, &off);
    expect_ok(t, (core_str_t){g_doc, n}, 16, NULL);
    for (i = 0; i < NELEM(bads); i++) {
        n = alt_doc(bads[i], &off);
        expect_err(t, (core_str_t){g_doc, n}, 16, NULL, JPULL_E_SYNTAX, off);
    }
}

/* ---- max_string ---- */

static void t_max_string_at_n_and_n_plus_1(ctest_t *t) {
    static const size_t ms[] = {0, 1, 2, 5, 40};
    size_t i, j;
    for (i = 0; i < NELEM(ms); i++) {
        jpull_limits_t lim = {JPULL_MAX_DEPTH, ms[i], false};
        char s[64];
        size_t n;
        for (j = 0; j < ms[i]; j++) {
            s[j] = (char)('a' + j % 26);
        }
        n = (size_t)snprintf(g_doc, sizeof g_doc, "[\"%.*s\"]", (int)ms[i], s);
        expect_ok(t, (core_str_t){g_doc, n}, 64, &lim);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "{\"%.*s\":1}", (int)ms[i], s);
        expect_ok(t, (core_str_t){g_doc, n}, 64, &lim);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "[\"%.*sZ\"]", (int)ms[i], s);
        expect_err(t, (core_str_t){g_doc, n}, 64, &lim, JPULL_E_LIMIT, 1);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "{\"\":1,\"%.*sZ\":1}", (int)ms[i], s);
        expect_err(t, (core_str_t){g_doc, n}, 64, &lim, JPULL_E_LIMIT, 6);
    }
}

static void t_max_string_counts_decoded_bytes(ctest_t *t) {
    jpull_limits_t l1 = {JPULL_MAX_DEPTH, 1, false}, l2 = {JPULL_MAX_DEPTH, 2, false}, l3 = {JPULL_MAX_DEPTH, 3, false}, l4 = {JPULL_MAX_DEPTH, 4, false};
    expect_ok(t, LIT("\"\\n\""), 16, &l1);               /* 2 source bytes, 1 decoded */
    expect_ok(t, LIT("\"\\u0041\""), 16, &l1);
    expect_err(t, LIT("\"\\u00e9\""), 16, &l1, JPULL_E_LIMIT, 0);
    expect_ok(t, LIT("\"\\u00e9\""), 16, &l2);
    expect_ok(t, LIT("\"\xc3\xa9\""), 16, &l2);
    expect_err(t, LIT("\"\xc3\xa9\""), 16, &l1, JPULL_E_LIMIT, 0);
    expect_ok(t, LIT("\"\\u20ac\""), 16, &l3);
    expect_err(t, LIT("\"\\u20ac\""), 16, &l2, JPULL_E_LIMIT, 0);
    expect_ok(t, LIT("\"\\ud83d\\ude00\""), 16, &l4);
    expect_err(t, LIT("\"\\ud83d\\ude00\""), 16, &l3, JPULL_E_LIMIT, 0);
    expect_ok(t, LIT("\"\xf0\x9f\x98\x80\""), 16, &l4);
    expect_err(t, LIT("\"\xf0\x9f\x98\x80\""), 16, &l3, JPULL_E_LIMIT, 0);
    expect_ok(t, LIT("\"\\u0000\\u0000\""), 16, &l2);
    expect_err(t, LIT("\"\\u0000\\u0000\\u0000\""), 16, &l2, JPULL_E_LIMIT, 0);
}

static void t_max_string_does_not_limit_numbers_or_structure(ctest_t *t) {
    jpull_limits_t l1 = {JPULL_MAX_DEPTH, 1, false};
    expect_ok(t, LIT("[1234567890,true,false,null,[],{}]"), 16, &l1);
}

static void t_limit_error_wins_over_a_later_error_in_the_string(ctest_t *t) {
    jpull_limits_t l2 = {JPULL_MAX_DEPTH, 2, false};
    expect_err(t, LIT("[\"abc\x01\"]"), 16, &l2, JPULL_E_LIMIT, 1);
    expect_err(t, LIT("[\"abc\\q\"]"), 16, &l2, JPULL_E_LIMIT, 1);
    expect_err(t, LIT("[\"abc"), 16, &l2, JPULL_E_LIMIT, 1);
    expect_err(t, LIT("[\"a\x01" "bc\"]"), 16, &l2, JPULL_E_SYNTAX, 3);   /* the bad byte comes first */
    expect_err(t, LIT("[\"a\xc3(\"]"), 16, &l2, JPULL_E_UTF8, 3);
}

/* ---- scratch ---- */

static void t_scratch_for_strings_at_n_and_n_plus_1(ctest_t *t) {
    static const size_t caps[] = {0, 1, 2, 5, 16};
    size_t i, j;
    for (i = 0; i < NELEM(caps); i++) {
        char s[32];
        size_t n;
        for (j = 0; j < caps[i]; j++) {
            s[j] = (char)('a' + j % 26);
        }
        n = (size_t)snprintf(g_doc, sizeof g_doc, "[\"%.*s\"]", (int)caps[i], s);
        expect_ok(t, (core_str_t){g_doc, n}, caps[i], NULL);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "{\"%.*s\":\"%.*s\"}", (int)caps[i], s, (int)caps[i], s);
        expect_ok(t, (core_str_t){g_doc, n}, caps[i], NULL);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "[\"%.*sZ\"]", (int)caps[i], s);
        expect_err(t, (core_str_t){g_doc, n}, caps[i], NULL, JPULL_E_NOMEM, 1);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "{\"%.*sZ\":1}", (int)caps[i], s);
        expect_err(t, (core_str_t){g_doc, n}, caps[i], NULL, JPULL_E_NOMEM, 1);
        n = (size_t)snprintf(g_doc, sizeof g_doc, "[1,\"%.*sZ\"]", (int)caps[i], s);
        if (caps[i] > 0) {
            expect_err(t, (core_str_t){g_doc, n}, caps[i], NULL, JPULL_E_NOMEM, 3);
        }
    }
}

static void t_scratch_counts_decoded_bytes(ctest_t *t) {
    expect_ok(t, LIT("\"\\n\\n\""), 2, NULL);
    expect_err(t, LIT("\"\\n\\n\\n\""), 2, NULL, JPULL_E_NOMEM, 0);
    expect_ok(t, LIT("\"\\u00e9\""), 2, NULL);
    expect_err(t, LIT("\"\\u00e9\""), 1, NULL, JPULL_E_NOMEM, 0);
    expect_ok(t, LIT("\"\\ud83d\\ude00\""), 4, NULL);
    expect_err(t, LIT("\"\\ud83d\\ude00\""), 3, NULL, JPULL_E_NOMEM, 0);
    expect_ok(t, LIT("\"\xe2\x82\xac\""), 3, NULL);
    expect_err(t, LIT("\"\xe2\x82\xac\""), 2, NULL, JPULL_E_NOMEM, 0);
    expect_ok(t, LIT("\"\\u0000\\u0000\""), 2, NULL);
}

static void t_scratch_is_reused_between_tokens(ctest_t *t) {
    expect_ok(t, LIT("{\"abc\":\"def\",\"ghi\":[\"jkl\",\"mno\"],\"pqr\":123}"), 3, NULL);
    expect_ok(t, LIT("[\"abc\",123,\"def\",456,\"ghi\"]"), 3, NULL);
}

static void t_scratch_for_numbers_at_n_and_n_plus_1(ctest_t *t) {
    expect_ok(t, LIT("[123]"), 3, NULL);
    expect_err(t, LIT("[1234]"), 3, NULL, JPULL_E_NOMEM, 1);
    expect_ok(t, LIT("-1.5e+10"), 8, NULL);
    expect_err(t, LIT("-1.5e+10"), 7, NULL, JPULL_E_NOMEM, 0);
    expect_ok(t, LIT("{\"a\":-0.25}"), 5, NULL);
    expect_err(t, LIT("{\"a\":-0.25}"), 4, NULL, JPULL_E_NOMEM, 5);
    expect_ok(t, LIT("1"), 1, NULL);
    expect_err(t, LIT("1"), 0, NULL, JPULL_E_NOMEM, 0);
    expect_err(t, LIT("[true,12]"), 1, NULL, JPULL_E_NOMEM, 6);
    expect_ok(t, LIT("[true,12]"), 2, NULL);
    expect_ok(t, LIT("[true,false,null,[],{}]"), 0, NULL);     /* nothing here needs the scratch */
}

static void t_limit_versus_nomem_precedence(ctest_t *t) {
    jpull_limits_t lo = {JPULL_MAX_DEPTH, 3, false}, eq = {JPULL_MAX_DEPTH, 4, false}, hi = {JPULL_MAX_DEPTH, 9, false};
    expect_err(t, LIT("\"abcd\""), 8, &lo, JPULL_E_LIMIT, 0);     /* max_string < cap */
    expect_ok(t, LIT("\"abc\""), 8, &lo);
    expect_err(t, LIT("\"abcde\""), 4, &eq, JPULL_E_NOMEM, 0);    /* equal: NOMEM */
    expect_err(t, LIT("\"abcde\""), 4, &hi, JPULL_E_NOMEM, 0);    /* max_string > cap */
    expect_ok(t, LIT("\"abcd\""), 4, &hi);
}

static void t_nomem_wins_over_a_later_error_in_the_string(ctest_t *t) {
    expect_err(t, LIT("[\"abcd\x01\"]"), 3, NULL, JPULL_E_NOMEM, 1);
    expect_err(t, LIT("[\"abcd"), 3, NULL, JPULL_E_NOMEM, 1);
    expect_err(t, LIT("[\"ab\x01" "cd\"]"), 3, NULL, JPULL_E_SYNTAX, 4);
}

static void same(ctest_t *t, const char *got, const char *want) {
    if (strcmp(got, want) != 0) {
        CHECK_EQ_STR(t, got, want);
    } else {
        CHECK(t, true);
    }
}

#define CANARY 0xAA
#define CANARY_LEN 40u
static bool canary_ok(size_t cap) {
    size_t i;
    for (i = cap; i < CANARY_LEN; i++) {
        if (g_scratch[i] != CANARY) {
            return false;
        }
    }
    return true;
}

static void canary_case(ctest_t *t, core_str_t in, size_t cap, const char *want) {
    cfg_t c = {cap, NULL, g_cuts, 0};
    size_t i;
    memset(g_scratch, CANARY, CANARY_LEN);
    run(in, &c);
    same(t, g_tr, want);
    CHECK(t, canary_ok(cap));
    for (i = 0; i < in.len && i < 512; i++) {
        g_cuts[i] = i + 1;
    }
    memset(g_scratch, CANARY, CANARY_LEN);
    c.ncuts = in.len < 512 ? in.len : 512;
    run(in, &c);
    same(t, g_tr, want);
    CHECK(t, canary_ok(cap));
}

static void t_scratch_is_never_written_past_its_capacity(ctest_t *t) {
    canary_case(t, LIT("\"abc\""), 3, "S@0<abc> END@5");
    canary_case(t, LIT("\"abcd\""), 3, "E4@0");
    canary_case(t, LIT("123"), 3, "N@0<123> END@3");
    canary_case(t, LIT("1234"), 3, "E4@0");
    canary_case(t, LIT("{\"abc\":123}"), 3, "{@0 K@1<abc> N@7<123> }@10 END@11");
    canary_case(t, LIT("{\"abcd\":1}"), 3, "{@0 E4@1");
    canary_case(t, LIT("\"\\u00e9a\""), 3, "S@0<\\xc3\\xa9a> END@9");
    canary_case(t, LIT("\"\\u00e9ab\""), 3, "E4@0");
    canary_case(t, LIT("\"\\ud83d\\ude00\""), 3, "E4@0");
    canary_case(t, LIT("\"\xf0\x9f\x98\x80\""), 3, "E4@0");
    canary_case(t, LIT("\"\xe2\x82\xac\""), 3, "S@0<\\xe2\\x82\\xac> END@5");
    canary_case(t, LIT("\"\""), 0, "S@0<> END@2");
    canary_case(t, LIT("\"a\""), 0, "E4@0");
}

CTEST_SUITE("limits",
    {"depth_at_n_and_n_plus_1", t_depth_at_n_and_n_plus_1},
    {"depth_zero_is_scalars_only", t_depth_zero_is_scalars_only},
    {"default_depth_is_the_maximum", t_default_depth_is_the_maximum},
    {"depth_siblings_reuse_levels", t_depth_siblings_reuse_levels},
    {"container_kinds_are_tracked_at_every_level", t_container_kinds_are_tracked_at_every_level},
    {"max_string_at_n_and_n_plus_1", t_max_string_at_n_and_n_plus_1},
    {"max_string_counts_decoded_bytes", t_max_string_counts_decoded_bytes},
    {"max_string_does_not_limit_numbers_or_structure", t_max_string_does_not_limit_numbers_or_structure},
    {"limit_error_wins_over_a_later_error", t_limit_error_wins_over_a_later_error_in_the_string},
    {"scratch_for_strings_at_n_and_n_plus_1", t_scratch_for_strings_at_n_and_n_plus_1},
    {"scratch_counts_decoded_bytes", t_scratch_counts_decoded_bytes},
    {"scratch_is_reused_between_tokens", t_scratch_is_reused_between_tokens},
    {"scratch_for_numbers_at_n_and_n_plus_1", t_scratch_for_numbers_at_n_and_n_plus_1},
    {"limit_versus_nomem_precedence", t_limit_versus_nomem_precedence},
    {"nomem_wins_over_a_later_error", t_nomem_wins_over_a_later_error_in_the_string},
    {"scratch_is_never_written_past_its_capacity", t_scratch_is_never_written_past_its_capacity})
