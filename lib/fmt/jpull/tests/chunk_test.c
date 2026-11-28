/* Tests for jpull.h: chunk-split invariance (the token stream, offsets and errors do not depend on how the input is
 * chunked), token timing across chunks, O(1) memory over a 64 KiB document. Public header only. */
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

static size_t g_cuts[1024];
static char g_ref[TR_CAP];

static bool clean(const char *tr) {
    return strstr(tr, "STUCK") == NULL && strstr(tr, "FEEDFAIL") == NULL && strstr(tr, "INITFAIL") == NULL &&
           strstr(tr, "MISMATCH") == NULL && strstr(tr, "LOOP") == NULL && strstr(tr, "OVF") == NULL &&
           (strstr(tr, "END@") != NULL || strstr(tr, " E") != NULL || tr[0] == 'E');
}

/* Runs `in` with the given cuts and checks the transcript equals g_ref. */
static void same_as_ref(ctest_t *t, core_str_t in, const size_t *cuts, size_t ncuts, size_t cap) {
    cfg_t c = {cap, NULL, cuts, ncuts};
    run(in, &c);
    if (strcmp(g_tr, g_ref) != 0) {
        CHECK_EQ_STR(t, g_tr, g_ref);
    } else {
        CHECK(t, true);
    }
}

/* Every single split point (stride apart for long inputs), byte-at-a-time, fixed chunk sizes, and (short inputs)
 * every pair of split points. */
static void invariance(ctest_t *t, core_str_t in) {
    size_t i, j, stride = in.len > 200 ? in.len / 97 + 1 : 1, k;
    CHECK(t, clean(whole(in)));
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    for (i = 0; i <= in.len; i += stride) {
        g_cuts[0] = i;
        same_as_ref(t, in, g_cuts, 1, 4096);
    }
    for (i = 0; i < in.len && i < 1024; i++) {
        g_cuts[i] = i + 1;
    }
    same_as_ref(t, in, g_cuts, in.len < 1024 ? in.len : 1024, 4096);
    for (k = 2; k <= 7; k += 2) {
        size_t n = 0;
        for (i = k; i < in.len && n < 1024; i += k) {
            g_cuts[n++] = i;
        }
        same_as_ref(t, in, g_cuts, n, 4096);
    }
    if (in.len <= 36) {
        for (i = 0; i <= in.len; i++) {
            for (j = i; j <= in.len; j++) {
                g_cuts[0] = i;
                g_cuts[1] = j;
                same_as_ref(t, in, g_cuts, 2, 4096);
            }
        }
    }
}

static void all_docs(ctest_t *t, const core_str_t *docs, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        invariance(t, docs[i]);
    }
}

#define ALL_DOCS(t, arr) all_docs((t), (arr), NELEM(arr))

static void t_split_scalars_and_literals(ctest_t *t) {
    static const core_str_t docs[] = {
        LIT("1"), LIT("-0"), LIT("12345"), LIT("-1.5e+10"), LIT("0.25E-3"), LIT("true"), LIT("false"), LIT("null"),
        LIT(" null "), LIT("\"x\""), LIT("\"\""), LIT(" \t\r\n 7 \n"), LIT("[true,false,null]"), LIT("[ null , true ]"),
        LIT("[0,10,-10,1.5,2e3,2E+3,2e-3]"),
    };
    ALL_DOCS(t, docs);
}

static void t_split_strings_and_escapes(ctest_t *t) {
    static const core_str_t docs[] = {
        LIT("\"a\\nb\\tc\\\\d\\/e\\\"f\\b\\f\\r\""), LIT("\"\\u00e9\\u20AC\\u0041\\u0000z\""),
        LIT("\"\\ud83d\\ude00x\\uD83D\\uDE00\""), LIT("\"\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80z\""),
        LIT("[\"\\u0061\",\"\xf0\x9f\x98\x80\"]"), LIT("{\"k\\u0065y\":\"v\\u0061l\",\"\xc3\xa9\":\"\xe2\x82\xac\"}"),
        LIT("\"0123456789abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ\""),
    };
    ALL_DOCS(t, docs);
}

static void t_split_structures(ctest_t *t) {
    static const core_str_t docs[] = {
        LIT("[]"), LIT("{}"), LIT("[[[[]]]]"), LIT("{\"a\":{\"b\":{\"c\":[1,{\"d\":null}]}}}"), LIT("[{},{},[],[]]"),
        LIT("{\"a\":1,\"b\":[true,false],\"c\":\"s\",\"d\":{\"e\":-2.5e1}}"), LIT(" { \"a\" : [ 1 , 2 ] , \"b\" : { } } "),
        LIT("[1,[2,[3,[4,[5,[6]]]]]]"), LIT("{\"\":{\"\":[\"\",\"\"]}}"),
    };
    ALL_DOCS(t, docs);
}

static void t_split_invalid_documents(ctest_t *t) {
    static const core_str_t docs[] = {
        LIT(""), LIT(" "), LIT("["), LIT("[1"), LIT("[1,]"), LIT("{\"a\":1,}"), LIT("{\"a\" 1}"), LIT("tru"), LIT("trux"),
        LIT("nul"), LIT("1x"), LIT("01"), LIT("-"), LIT("-x"), LIT("1."), LIT("1.x"), LIT("1e"), LIT("1e+"), LIT("[1.]"),
        LIT("\"abc"), LIT("\"a\\x\""), LIT("\"\\u12\""), LIT("\"\\u12zz\""), LIT("\"a\x01\""), LIT("\"\xc3(\""),
        LIT("\"\xe2\x82\""), LIT("\"\xf0\x9f\x98\""), LIT("\"\xed\xa0\x80\""), LIT("\"\\ud800\""), LIT("\"\\ud800\\u0041\""),
        LIT("\"\\ud800\\ud800\""), LIT("\"\\udc00\""), LIT("[1]x"), LIT("1 2"), LIT("{}}"), LIT("]"), LIT("\xef\xbb\xbf" "1"),
        LIT("[\"\xc3\"]"), LIT("{\"a\":[1,2}"), LIT("{\"a\":nul}"),
    };
    ALL_DOCS(t, docs);
}

static void t_split_with_empty_chunks(ctest_t *t) {
    static const size_t cuts[] = {0, 0, 2, 2, 2, 5, 5, 9, 9};
    core_str_t in = LIT("{\"a\":[1,\"b\"]}");
    cfg_t c = {64, NULL, cuts, NELEM(cuts)};
    CHECK(t, clean(whole(in)));
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, g_ref);
    CHECK(t, strstr(g_ref, "END@13") != NULL);
    CHECK_EQ_STR(t, whole(LIT("")), "E1@0");
}

static void t_token_timing_across_chunks(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[\"a\",tru"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);      /* complete at its closing quote */
    CHECK(t, core_str_eq(tok.text, LIT("a")));
    CHECK_EQ_U64(t, tok.offset, 1);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* "tru" is not complete */
    CHECK_EQ_U64(t, tok.offset, 8);
    CHECK(t, jpull_feed(&p, LIT("e"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_TRUE);        /* complete at its last letter, no delimiter needed */
    CHECK_EQ_U64(t, tok.offset, 5);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK_EQ_U64(t, tok.offset, 9);
    CHECK(t, jpull_feed(&p, LIT(",-1"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);   /* "-1" may continue */
    CHECK_EQ_U64(t, tok.offset, 12);
    CHECK(t, jpull_feed(&p, LIT("0]"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK(t, core_str_eq(tok.text, LIT("-10")));
    CHECK_EQ_U64(t, tok.offset, 10);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
    CHECK_EQ_U64(t, tok.offset, 13);
}

static void t_string_carried_over_in_scratch(ctest_t *t) {
    static const char doc[] = "[\"ab\\u00e9\\ud83d\\ude00cd\"]";    /* decoded: ab, e-acute, emoji, cd = 10 bytes */
    size_t i;
    for (i = 0; i < 25; i++) {   /* the closing quote is at index 24 */
        jpull_t p;
        jpull_tok_t tok;
        CHECK(t, jpull_init(&p, g_scratch, 10, NULL));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
        CHECK(t, jpull_feed(&p, (core_str_t){doc, i}, false));
        CHECK_EQ_I64(t, jpull_next(&p, &tok), i >= 1 ? JP_BEGIN_ARR : JP_NEED_MORE);
        if (i >= 1) {
            CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
        }
        CHECK(t, jpull_feed(&p, (core_str_t){doc + i, sizeof doc - 1 - i}, true));
        if (i < 1) {
            CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
        }
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_STRING);
        CHECK(t, core_str_eq(tok.text, LIT("ab\xc3\xa9\xf0\x9f\x98\x80" "cd")));
        CHECK_EQ_U64(t, tok.offset, 1);
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_ARR);
        CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END);
    }
}

/* ---- a 64 KiB document of 6-digit codes, parsed with 8 bytes of scratch ---- */
#define NCODES 8000u
static char g_big[NCODES * 9 + 32];

static size_t build_big(void) {
    size_t n = 0, i;
    memcpy(g_big, "{\"codes\":[", 10);
    n = 10;
    for (i = 0; i < NCODES; i++) {
        (void)snprintf(g_big + n, 10, "%s\"%06zu\"", i ? "," : "", i * 7u % 1000000u);
        n += i ? 9 : 8;
    }
    memcpy(g_big + n, "]}", 2);
    return n + 2;
}

static bool stream_big(size_t chunk, size_t *count) {
    size_t n = build_big(), fed = 0, bad = 0;
    char want[8];
    jpull_t p;
    jpull_tok_t tok;
    *count = 0;
    if (!jpull_init(&p, g_scratch, 8, NULL)) {
        return false;
    }
    for (;;) {
        jpull_kind_t k = jpull_next(&p, &tok);
        if (k == JP_NEED_MORE) {
            size_t m = n - fed < chunk ? n - fed : chunk;
            if (!jpull_feed(&p, (core_str_t){g_big + fed, m}, fed + m == n)) {
                return false;
            }
            fed += m;
        } else if (k == JP_STRING) {
            (void)snprintf(want, sizeof want, "%06zu", *count * 7u % 1000000u);
            bad += !(tok.text.len == 6 && memcmp(tok.text.ptr, want, 6) == 0);
            (*count)++;
        } else if (k == JP_END || k == JP_ERROR) {
            return k == JP_END && bad == 0 && tok.offset == n;
        }
    }
}

static void t_large_document_constant_memory(ctest_t *t) {
    static const size_t sizes[] = {1, 7, 100, 4096, 70000};
    size_t i, count;
    CHECK(t, build_big() > 64u * 1024u);
    for (i = 0; i < NELEM(sizes); i++) {
        CHECK(t, stream_big(sizes[i], &count));
        CHECK_EQ_U64(t, count, NCODES);
    }
}

static void same(ctest_t *t, const char *got, const char *want) {
    if (strcmp(got, want) != 0) {
        CHECK_EQ_STR(t, got, want);
    } else {
        CHECK(t, true);
    }
}

/* The whole transcript must equal `want` exactly, in one chunk, split at every point, and one byte per chunk. */
static void exact(ctest_t *t, core_str_t in, size_t cap, const jpull_limits_t *lim, const char *want) {
    cfg_t c = {cap, lim, g_cuts, 0};
    size_t i;
    run(in, &c);
    same(t, g_tr, want);
    for (i = 0; i <= in.len && i < 512; i++) {
        g_cuts[0] = i;
        c.ncuts = 1;
        run(in, &c);
        same(t, g_tr, want);
    }
    for (i = 0; i < in.len && i < 512; i++) {
        g_cuts[i] = i + 1;
    }
    c.ncuts = in.len < 512 ? in.len : 512;
    run(in, &c);
    same(t, g_tr, want);
}

static void t_exact_string_errors(ctest_t *t) {
    exact(t, LIT("\"\\q\""), 16, NULL, "E1@2");
    exact(t, LIT("\"\x01"), 16, NULL, "E1@1");
    exact(t, LIT("\"\x01\""), 16, NULL, "E1@1");
    exact(t, LIT("\"\xff\""), 16, NULL, "E5@1");
    exact(t, LIT("\"\\u12g4\""), 16, NULL, "E1@5");
    exact(t, LIT("\"\\udc00\""), 16, NULL, "E5@1");
    exact(t, LIT("\"\\ud800A\""), 16, NULL, "E5@1");
    exact(t, LIT("\"\xe2\x82"), 16, NULL, "E5@1");
    exact(t, LIT("\"\\ud800"), 16, NULL, "E5@1");
    exact(t, LIT("[1,\"\\q\"]"), 16, NULL, "[@0 N@1<1> E1@5");
    exact(t, LIT("{\"a\":\"\xff\"}"), 16, NULL, "{@0 K@1<a> E5@6");
    exact(t, LIT("\"abc"), 16, NULL, "E1@4");
}

static void t_exact_number_errors(ctest_t *t) {
    exact(t, LIT("-"), 16, NULL, "E6@1");
    exact(t, LIT("1."), 16, NULL, "E6@2");
    exact(t, LIT("1e"), 16, NULL, "E6@2");
    exact(t, LIT("[-]"), 16, NULL, "[@0 E6@2");
    exact(t, LIT("[1e,2]"), 16, NULL, "[@0 E6@3");
    exact(t, LIT("01"), 16, NULL, "E6@1");
    exact(t, LIT("1e+"), 16, NULL, "E6@3");
}

static void t_exact_limit_errors(ctest_t *t) {
    jpull_limits_t d1 = {1, SIZE_MAX, false}, s2 = {64, 2, false};
    exact(t, LIT("123"), 2, NULL, "E4@0");
    exact(t, LIT("[[") , 16, &d1, "[@0 E2@1");
    exact(t, LIT("[\"abc\"]"), 16, &s2, "[@0 E3@1");
    exact(t, LIT("[\"abc\"]"), 2, NULL, "[@0 E4@1");
    exact(t, LIT("{\"abc\":1}"), 2, NULL, "{@0 E4@1");
}

static void t_zero_with_exponent(ctest_t *t) {
    exact(t, LIT("0e+1"), 16, NULL, "N@0<0e+1> END@4");
    exact(t, LIT("0E-1"), 16, NULL, "N@0<0E-1> END@4");
    exact(t, LIT("0e1"), 16, NULL, "N@0<0e1> END@3");
    exact(t, LIT("-0e+1"), 16, NULL, "N@0<-0e+1> END@5");
    exact(t, LIT("[0e+1,0.5E+0]"), 16, NULL, "[@0 N@1<0e+1> N@6<0.5E+0> ]@12 END@13");
}

CTEST_SUITE("chunk",
    {"split_scalars_and_literals", t_split_scalars_and_literals},
    {"split_strings_and_escapes", t_split_strings_and_escapes},
    {"split_structures", t_split_structures},
    {"split_invalid_documents", t_split_invalid_documents},
    {"split_with_empty_chunks", t_split_with_empty_chunks},
    {"token_timing_across_chunks", t_token_timing_across_chunks},
    {"string_carried_over_in_scratch", t_string_carried_over_in_scratch},
    {"large_document_constant_memory", t_large_document_constant_memory},
    {"exact_string_errors", t_exact_string_errors},
    {"exact_number_errors", t_exact_number_errors},
    {"exact_limit_errors", t_exact_limit_errors},
    {"zero_with_exponent", t_zero_with_exponent})
