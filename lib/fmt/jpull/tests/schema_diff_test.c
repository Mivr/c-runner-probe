/* Tests for jpull.h: schema mode against jdom. With every object declared with a superset of the keys used, jpull must
 * reject exactly what jdom rejects, with jdom's code and offset, repeated keys included. Public header only. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/arena.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jdom/jdom.h"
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
    if (tok->overlong) {
        put("OVERLONG ");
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

static unsigned char g_mem[1u << 16];
static core_arena_t g_a;
static size_t g_bad;

static const core_str_t K_ALL[] = {LIT("a"), LIT("b"), LIT(""), {"\xc3\xa9", 2}};
static const jpull_schema_t S_ALL = {K_ALL, 4};
static const jpull_schema_t *const ALL_OBJECTS[] = {&S_ALL, &S_ALL, &S_ALL, &S_ALL, &S_ALL, &S_ALL};

/* jdom's verdict on `in` against jpull with every object declared with a superset of the keys used. */
static void compare(ctest_t *t, core_str_t in) {
    const json_value_t *root;
    size_t off = 0;
    char want[48];
    cfg_t c = {64, NULL, NULL, 0, ALL_OBJECTS, NELEM(ALL_OBJECTS)};
    json_err_t e;
    if (!core_arena_init(&g_a, g_mem, sizeof g_mem)) {
        g_bad++;
        return;
    }
    e = json_parse(&g_a, in, NULL, &root, &off);
    if (e == JSON_OK) {
        (void)snprintf(want, sizeof want, "END@%zu", in.len);
    } else {
        (void)snprintf(want, sizeof want, "E%d@%zu", (int)e, off);
    }
    run(in, &c);
    if (strlen(g_tr) < strlen(want) || strcmp(g_tr + strlen(g_tr) - strlen(want), want) != 0 ||
        strstr(g_tr, "SCHEMAFAIL") != NULL) {
        if (g_bad++ < 5) {
            CHECK_EQ_STR(t, g_tr, want);
        }
    }
}

static const char *const KEYS[] = {"\"a\"", "\"b\"", "\"\\u0061\"", "\"\"", "\"\xc3\xa9\"", "\"\\u00e9\""};

static void t_repeated_keys_in_flat_objects(ctest_t *t) {
    char buf[128];
    size_t i, j, k;
    for (i = 0; i < NELEM(KEYS); i++) {
        for (j = 0; j < NELEM(KEYS); j++) {
            size_t n = (size_t)snprintf(buf, sizeof buf, "{%s:1,%s:2}", KEYS[i], KEYS[j]);
            compare(t, (core_str_t){buf, n});
            for (k = 0; k < NELEM(KEYS); k++) {
                n = (size_t)snprintf(buf, sizeof buf, "{%s:1,%s:[2],%s:{}}", KEYS[i], KEYS[j], KEYS[k]);
                compare(t, (core_str_t){buf, n});
                n = (size_t)snprintf(buf, sizeof buf, "{%s:1, %s :2 , %s}", KEYS[i], KEYS[j], KEYS[k]);
                compare(t, (core_str_t){buf, n});
            }
        }
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

static void t_repeated_keys_in_nested_objects(ctest_t *t) {
    char buf[160];
    size_t i, j, k;
    for (i = 0; i < NELEM(KEYS); i++) {
        for (j = 0; j < NELEM(KEYS); j++) {
            for (k = 0; k < NELEM(KEYS); k++) {
                size_t n = (size_t)snprintf(buf, sizeof buf, "{%s:{%s:1,%s:2},%s:{%s:3}}", KEYS[i], KEYS[j], KEYS[k],
                                            KEYS[k], KEYS[i]);
                compare(t, (core_str_t){buf, n});
                n = (size_t)snprintf(buf, sizeof buf, "[{%s:1},{%s:2,%s:3}]", KEYS[i], KEYS[j], KEYS[k]);
                compare(t, (core_str_t){buf, n});
                n = (size_t)snprintf(buf, sizeof buf, "{%s:[{%s:1}],%s:[{%s:1,%s:2}]}", KEYS[i], KEYS[i], KEYS[j], KEYS[k], KEYS[i]);
                compare(t, (core_str_t){buf, n});
            }
        }
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

static void t_errors_before_and_after_a_repeat(ctest_t *t) {
    static const core_str_t docs[] = {
        LIT("{\"a\":1,\"a\":01}"), LIT("{\"a\":1,\"a\" 2}"), LIT("{\"a\":1,\"a\"}"), LIT("{\"a\":1,\"a\":}"), LIT("{\"a\":1,\"a"),
        LIT("{\"a\":1,\"b\":[}"), LIT("{\"a\":x,\"a\":1}"), LIT("{\"a\":1 \"a\":1}"), LIT("{\"a\":1,\"a\\q\":1}"),
        LIT("{\"a\":1,\"a\":\"\\ud800\"}"), LIT("{\"a\":1,\"b\":1,\"a\":1,}"), LIT("{\"a\":1,\"\xc3(\":1}"), LIT("{\"b\":1,\"b\":1}x"),
    };
    size_t i;
    for (i = 0; i < NELEM(docs); i++) {
        compare(t, docs[i]);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

CTEST_SUITE("schema_diff",
    {"repeated_keys_in_flat_objects", t_repeated_keys_in_flat_objects},
    {"repeated_keys_in_nested_objects", t_repeated_keys_in_nested_objects},
    {"errors_before_and_after_a_repeat", t_errors_before_and_after_a_repeat})
