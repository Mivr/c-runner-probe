/* Tests for jpull.h schema mode: declared key sets, unknown keys, repeated keys, nested objects, the nesting
 * limit, jpull_schema misuse, and chunk invariance with schemas. Public header only. */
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
 * SCHEMAFAIL, INITFAIL, STUCK (NEED_MORE with nothing left to feed), FEEDFAIL, KINDMISMATCH, ERRMISMATCH, LOOP, OVF. */
#define TR_CAP (1u << 16)
typedef struct {
    size_t cap;              /* scratch capacity */
    const jpull_limits_t *lim;
    const size_t *cuts;      /* ascending chunk boundaries; the remainder after the last cut is the last chunk */
    size_t ncuts;
    const jpull_schema_t *const *schemas;   /* schemas[k] is declared for the k-th object (NULL: none) */
    size_t nschemas;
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
    size_t ci = 0, fed = 0, guard, nobj = 0;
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
        if (k == JP_BEGIN_OBJ && nobj < c->nschemas && c->schemas[nobj] != NULL && !jpull_schema(&p, c->schemas[nobj])) {
            put(" SCHEMAFAIL");
        }
        nobj += k == JP_BEGIN_OBJ;
        if (k == JP_END || k == JP_ERROR) {
            return;
        }
    }
    put(" LOOP");
}

static char g_ref[TR_CAP];
static size_t g_cuts[512];

static const core_str_t K_A[] = {LIT("a")};
static const core_str_t K_AB[] = {LIT("a"), LIT("b")};
static const core_str_t K_XY[] = {LIT("x"), LIT("y")};
static const core_str_t K_P[] = {LIT("p")};
static const core_str_t K_ENC[] = {{"\xc3\xa9", 2}, {"a\0b", 3}};
static const jpull_schema_t S_A = {K_A, 1};
static const jpull_schema_t S_AB = {K_AB, 2};
static const jpull_schema_t S_XY = {K_XY, 2};
static const jpull_schema_t S_P = {K_P, 1};
static const jpull_schema_t S_ENC = {K_ENC, 2};
static const jpull_schema_t S_NONE = {NULL, 0};

typedef const jpull_schema_t *sp_t;

static const char *sch_run(core_str_t in, const sp_t *s, size_t n, size_t cap, const jpull_limits_t *lim) {
    cfg_t c = {cap, lim, NULL, 0, s, n};
    run(in, &c);
    return g_tr;
}

/* Whole-document transcript must equal `want`; then every split point and byte-wise must give the same. */
static void check_sch(ctest_t *t, core_str_t in, const sp_t *s, size_t n, const char *want) {
    cfg_t c = {64, NULL, g_cuts, 1, s, n};
    size_t i;
    CHECK_EQ_STR(t, sch_run(in, s, n, 64, NULL), want);
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    for (i = 0; i <= in.len; i++) {
        g_cuts[0] = i;
        c.ncuts = 1;
        run(in, &c);
        if (strcmp(g_tr, g_ref) != 0) {
            CHECK_EQ_STR(t, g_tr, g_ref);
        }
    }
    for (i = 0; i < in.len && i < 512; i++) {
        g_cuts[i] = i + 1;
    }
    c.ncuts = in.len < 512 ? in.len : 512;
    run(in, &c);
    CHECK_EQ_STR(t, g_tr, g_ref);
}

static void t_declared_keys_are_accepted(ctest_t *t) {
    static const sp_t one[] = {&S_AB};
    check_sch(t, LIT("{\"a\":1,\"b\":2}"), one, 1, "{@0 K@1<a> N@5<1> K@7<b> N@11<2> }@12 END@13");
    check_sch(t, LIT("{\"b\":2,\"a\":1}"), one, 1, "{@0 K@1<b> N@5<2> K@7<a> N@11<1> }@12 END@13");
    check_sch(t, LIT("{\"a\":[1,{\"zz\":2}]}"), one, 1, "{@0 K@1<a> [@5 N@6<1> {@8 K@9<zz> N@14<2> }@15 ]@16 }@17 END@18");
    check_sch(t, LIT("{\"b\":null}"), one, 1, "{@0 K@1<b> Z@5 }@9 END@10");
    check_sch(t, LIT("{}"), one, 1, "{@0 }@1 END@2");
    check_sch(t, LIT(" { \"a\" : 1 } "), one, 1, "{@1 K@3<a> N@9<1> }@11 END@13");
}

static void t_undeclared_key_is_an_error(ctest_t *t) {
    static const sp_t one[] = {&S_AB};
    check_sch(t, LIT("{\"a\":1,\"c\":2}"), one, 1, "{@0 K@1<a> N@5<1> E8@7");
    check_sch(t, LIT("{\"z\":1}"), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"ab\":1}"), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"A\":1}"), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"\":1}"), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"a\":1,\"b\":2,\"\\u0063\":3}"), one, 1, "{@0 K@1<a> N@5<1> K@7<b> N@11<2> E8@13");
    check_sch(t, LIT("{\"c\" 1}"), one, 1, "{@0 E8@1");           /* reported before the colon is examined */
    check_sch(t, LIT("{\"c\""), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"a\":1,"), one, 1, "{@0 K@1<a> N@5<1> E1@7");
}

static void t_repeated_key_is_a_syntax_error(ctest_t *t) {
    static const sp_t one[] = {&S_AB};
    check_sch(t, LIT("{\"a\":1,\"a\":2}"), one, 1, "{@0 K@1<a> N@5<1> E1@7");
    check_sch(t, LIT("{\"a\":1,\"b\":2,\"a\":3}"), one, 1, "{@0 K@1<a> N@5<1> K@7<b> N@11<2> E1@13");
    check_sch(t, LIT("{\"a\":1,\"\\u0061\":2}"), one, 1, "{@0 K@1<a> N@5<1> E1@7");       /* compared decoded */
    check_sch(t, LIT("{\"a\":1,\"a\" 2}"), one, 1, "{@0 K@1<a> N@5<1> E1@7");            /* before the colon */
    check_sch(t, LIT("{\"b\":{},\"b\":[]}"), one, 1, "{@0 K@1<b> {@5 }@6 E1@8");
}

static void t_keys_are_compared_by_decoded_bytes(ctest_t *t) {
    static const sp_t one[] = {&S_ENC};
    check_sch(t, LIT("{\"\\u00e9\":1,\"a\\u0000b\":2}"), one, 1,
              "{@0 K@1<\\xc3\\xa9> N@10<1> K@12<a\\x00b> N@23<2> }@24 END@25");
    check_sch(t, LIT("{\"\xc3\xa9\":1}"), one, 1, "{@0 K@1<\\xc3\\xa9> N@6<1> }@7 END@8");
    check_sch(t, LIT("{\"a\":1}"), one, 1, "{@0 E8@1");
    check_sch(t, LIT("{\"a\\u0000\":1}"), one, 1, "{@0 E8@1");
}

static void t_empty_schema_declares_no_keys(ctest_t *t) {
    static const sp_t one[] = {&S_NONE};
    check_sch(t, LIT("{}"), one, 1, "{@0 }@1 END@2");
    check_sch(t, LIT("{\"a\":1}"), one, 1, "{@0 E8@1");
}

static void t_no_schema_means_no_checks(ctest_t *t) {
    check_sch(t, LIT("{\"a\":1,\"a\":2,\"zz\":3}"), NULL, 0,
              "{@0 K@1<a> N@5<1> K@7<a> N@11<2> K@13<zz> N@18<3> }@19 END@20");
}

static void t_nested_objects_need_their_own_schema(ctest_t *t) {
    static const sp_t outer_only[] = {&S_XY};
    static const sp_t with_inner[] = {&S_XY, &S_A};
    static const sp_t three[] = {&S_XY, &S_A, &S_P};
    check_sch(t, LIT("{\"x\":{\"a\":1,\"a\":2},\"y\":{\"q\":1}}"), outer_only, 1,
              "{@0 K@1<x> {@5 K@6<a> N@10<1> K@12<a> N@16<2> }@17 K@19<y> {@23 K@24<q> N@28<1> }@29 }@30 END@31");
    check_sch(t, LIT("{\"x\":{\"a\":1,\"a\":2},\"y\":{\"q\":1}}"), with_inner, 2,
              "{@0 K@1<x> {@5 K@6<a> N@10<1> E1@12");
    check_sch(t, LIT("{\"x\":{\"a\":1},\"y\":{\"q\":1}}"), three, 3,
              "{@0 K@1<x> {@5 K@6<a> N@10<1> }@11 K@13<y> {@17 E8@18");
    check_sch(t, LIT("{\"x\":{\"x\":1}}"), outer_only, 1, "{@0 K@1<x> {@5 K@6<x> N@10<1> }@11 }@12 END@13");
    check_sch(t, LIT("{\"x\":{\"q\":1},\"x\":2}"), outer_only, 1,
              "{@0 K@1<x> {@5 K@6<q> N@10<1> }@11 E1@13");
    check_sch(t, LIT("{\"x\":{\"a\":{\"b\":1}}}"), with_inner, 2,
              "{@0 K@1<x> {@5 K@6<a> {@10 K@11<b> N@15<1> }@16 }@17 }@18 END@19");
}

static void t_schema_ends_with_its_object(ctest_t *t) {
    static const sp_t first_only[] = {&S_A};
    static const sp_t both[] = {&S_A, &S_A};
    check_sch(t, LIT("[{\"a\":1},{\"q\":1}]"), first_only, 1,
              "[@0 {@1 K@2<a> N@6<1> }@7 {@9 K@10<q> N@14<1> }@15 ]@16 END@17");
    check_sch(t, LIT("[{\"a\":1},{\"a\":2}]"), both, 2,
              "[@0 {@1 K@2<a> N@6<1> }@7 {@9 K@10<a> N@14<2> }@15 ]@16 END@17");
    check_sch(t, LIT("[{\"a\":1},{\"q\":1}]"), both, 2, "[@0 {@1 K@2<a> N@6<1> }@7 {@9 E8@10");
}

static void t_nesting_limit_of_schemas(ctest_t *t) {
    static const sp_t five[] = {&S_A, &S_A, &S_A, &S_A, &S_A};
    static const sp_t skip[] = {&S_A, NULL, &S_A, &S_A, &S_A};
    static const sp_t eight[] = {&S_A, &S_A, &S_A, &S_A, &S_A, &S_A, &S_A, &S_A};
    static char tr[TR_CAP];
    CHECK_EQ_U64(t, JPULL_SCHEMA_NEST, 4);
    (void)snprintf(tr, sizeof tr, "%s", sch_run(LIT("{\"a\":{\"a\":{\"a\":{\"a\":1}}}}"), five, 4, 8, NULL));
    CHECK(t, strstr(tr, "SCHEMAFAIL") == NULL && strstr(tr, "END@") != NULL);
    (void)snprintf(tr, sizeof tr, "%s", sch_run(LIT("{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":1}}}}}"), five, 5, 8, NULL));
    CHECK(t, strstr(tr, "{@20 SCHEMAFAIL") != NULL && strstr(tr, "END@") != NULL);   /* the 5th is refused */
    (void)snprintf(tr, sizeof tr, "%s", sch_run(LIT("{\"a\":{\"a\":{\"a\":{\"a\":{\"a\":1}}}}}"), skip, 5, 8, NULL));
    CHECK(t, strstr(tr, "SCHEMAFAIL") == NULL && strstr(tr, "END@") != NULL);          /* undeclared ones do not count */
    (void)snprintf(tr, sizeof tr, "%s",
                   sch_run(LIT("[{\"a\":{\"a\":{\"a\":{\"a\":1}}}},{\"a\":{\"a\":{\"a\":{\"a\":1}}}}]"), eight, 8, 8, NULL));
    CHECK(t, strstr(tr, "SCHEMAFAIL") == NULL && strstr(tr, "END@") != NULL);          /* closing objects frees slots */
}

static void t_thirty_two_keys(ctest_t *t) {
    static char names[JPULL_SCHEMA_MAX_KEYS][4];
    static core_str_t keys[JPULL_SCHEMA_MAX_KEYS];
    static char doc[512];
    jpull_schema_t s = {keys, JPULL_SCHEMA_MAX_KEYS};
    const jpull_schema_t *list[1];
    size_t i, n = 0, base;
    char want[64];
    list[0] = &s;
    CHECK_EQ_U64(t, JPULL_SCHEMA_MAX_KEYS, 32);
    for (i = 0; i < JPULL_SCHEMA_MAX_KEYS; i++) {
        (void)snprintf(names[i], sizeof names[i], "k%02zu", i);
        keys[i] = (core_str_t){names[i], 3};
    }
    doc[n++] = '{';
    for (i = 0; i < JPULL_SCHEMA_MAX_KEYS; i++) {
        n += (size_t)snprintf(doc + n, sizeof doc - n, "%s\"%s\":0", i ? "," : "", names[i]);
    }
    base = n;
    doc[n++] = '}';
    (void)snprintf(want, sizeof want, "END@%zu", n);
    CHECK(t, strstr(sch_run((core_str_t){doc, n}, list, 1, 8, NULL), want) != NULL);
    n = base + (size_t)snprintf(doc + base, sizeof doc - base, ",\"k31\":0}");
    (void)snprintf(want, sizeof want, "E1@%zu", base + 1);
    CHECK(t, strstr(sch_run((core_str_t){doc, n}, list, 1, 8, NULL), want) != NULL);
    n = base + (size_t)snprintf(doc + base, sizeof doc - base, ",\"k32\":0}");
    (void)snprintf(want, sizeof want, "E8@%zu", base + 1);
    CHECK(t, strstr(sch_run((core_str_t){doc, n}, list, 1, 8, NULL), want) != NULL);
    CHECK(t, strstr(g_tr, "END@") == NULL);
}

static void t_key_limit_errors_come_first(ctest_t *t) {
    static const sp_t one[] = {&S_A};
    jpull_limits_t lim = {JPULL_MAX_DEPTH, 2, false};
    CHECK_EQ_STR(t, sch_run(LIT("{\"abc\":1}"), one, 1, 8, &lim), "{@0 E3@1");
    CHECK_EQ_STR(t, sch_run(LIT("{\"abc\":1}"), one, 1, 2, NULL), "{@0 E4@1");
    CHECK_EQ_STR(t, sch_run(LIT("{\"ab\":1}"), one, 1, 8, &lim), "{@0 E8@1");
}

static void t_schema_call_rules(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    static core_str_t big[JPULL_SCHEMA_MAX_KEYS + 1];
    jpull_schema_t too_many, null_keys = {NULL, 3}, empty = {NULL, 0};
    size_t i;
    too_many = (jpull_schema_t){big, JPULL_SCHEMA_MAX_KEYS + 1};
    for (i = 0; i < JPULL_SCHEMA_MAX_KEYS + 1; i++) {
        big[i] = LIT("k");
    }
    CHECK(t, !jpull_schema(NULL, &S_A));
    CHECK(t, jpull_init(&p, g_scratch, 8, NULL));
    CHECK(t, !jpull_schema(&p, &S_A));                                  /* no token yet */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("[{\"a\":1}{}"), false));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_ARR);
    CHECK(t, !jpull_schema(&p, &S_A));                                  /* an array, not an object */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, !jpull_schema(&p, NULL));
    CHECK(t, !jpull_schema(&p, &too_many));
    CHECK(t, !jpull_schema(&p, &null_keys));
    CHECK(t, jpull_schema(&p, &S_A));                                   /* failed attempts changed nothing */
    CHECK(t, !jpull_schema(&p, &S_A));                                  /* once per object */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_KEY);
    CHECK(t, !jpull_schema(&p, &S_A));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_END_OBJ);
    CHECK(t, !jpull_schema(&p, &S_A));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);                   /* `}{`: no comma */
    CHECK(t, !jpull_schema(&p, &S_A));
    CHECK(t, jpull_init(&p, g_scratch, 8, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{}"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, jpull_schema(&p, &empty));                                 /* nkeys 0 with NULL keys is fine */
}

static void t_schema_arguments(ctest_t *t) {
    static const core_str_t keys[2] = {LIT("a"), LIT("b")};
    jpull_schema_t one_null = {NULL, 1}, two_null = {NULL, 2}, good = {keys, 2};
    jpull_t p;
    jpull_tok_t tok;
    CHECK(t, jpull_init(&p, g_scratch, 8, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NEED_MORE);
    CHECK(t, jpull_feed(&p, LIT("{\"b\":1,\"a\":2,\"c\":3}"), true));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_BEGIN_OBJ);
    CHECK(t, !jpull_schema(&p, &one_null));
    CHECK(t, !jpull_schema(&p, &two_null));
    CHECK(t, jpull_schema(&p, &good));                      /* the refusals changed nothing */
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_KEY);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_KEY);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_NUMBER);
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_KEY);
    CHECK_EQ_U64(t, tok.offset, 13);
}

CTEST_SUITE("schema",
    {"declared_keys_are_accepted", t_declared_keys_are_accepted},
    {"undeclared_key_is_an_error", t_undeclared_key_is_an_error},
    {"repeated_key_is_a_syntax_error", t_repeated_key_is_a_syntax_error},
    {"keys_are_compared_by_decoded_bytes", t_keys_are_compared_by_decoded_bytes},
    {"empty_schema_declares_no_keys", t_empty_schema_declares_no_keys},
    {"no_schema_means_no_checks", t_no_schema_means_no_checks},
    {"nested_objects_need_their_own_schema", t_nested_objects_need_their_own_schema},
    {"schema_ends_with_its_object", t_schema_ends_with_its_object},
    {"nesting_limit_of_schemas", t_nesting_limit_of_schemas},
    {"thirty_two_keys", t_thirty_two_keys},
    {"key_limit_errors_come_first", t_key_limit_errors_come_first},
    {"schema_call_rules", t_schema_call_rules},
    {"schema_arguments", t_schema_arguments})
