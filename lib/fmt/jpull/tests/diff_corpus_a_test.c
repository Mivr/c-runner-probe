/* Tests for jpull.h: differential against jdom over the string literals of jdom's own tests (part a of 3; each
 * literal also with its '^' marker removed): same accept/reject, same error code and offset, token stream equal to a
 * walk of jdom's DOM, and chunk invariance for every input. Repeated keys are the one difference (jpull has no key
 * memory without a schema): a key tracker in the test stands in for jdom's check. Public header only. */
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

#define S(s) {(s), sizeof(s) - 1}
#define DS_CAP (1u << 14)

static unsigned char g_mem[1u << 20];
static core_arena_t g_a;
static char g_ws[DS_CAP], g_ds[DS_CAP], g_ref[TR_CAP];
static size_t g_wn, g_dn, g_cuts[512], g_bad;

typedef struct {
    jpull_kind_t end;
    jpull_err_t err;
    uint64_t off;
    bool dup, bad;
    uint64_t dupoff, prev;
} scan_t;

static void emit(char *buf, size_t *n, char tag, const core_str_t *text) {
    size_t i;
    if (*n + 5 * (text ? text->len : 0) + 8 >= DS_CAP) {
        return;
    }
    buf[(*n)++] = tag;
    if (text != NULL) {
        buf[(*n)++] = '<';
        for (i = 0; i < text->len; i++) {
            unsigned char c = (unsigned char)text->ptr[i];
            if (c >= 0x20 && c <= 0x7e && c != '\\' && c != '<' && c != '>') {
                buf[(*n)++] = (char)c;
            } else {
                *n += (size_t)snprintf(buf + *n, 6, "\\x%02x", c);
            }
        }
        buf[(*n)++] = '>';
    }
    buf[(*n)++] = ' ';
    buf[*n] = '\0';
}

/* Repeated-key detector over the KEY tokens, standing in for jdom's duplicate check (jpull has none). */
typedef struct {
    char pool[4096];
    size_t plen, start[JPULL_MAX_DEPTH + 2], key_end[512], nkeys, key_off[512], depth;
} dups_t;

static bool dup_key(dups_t *d, core_str_t k) {
    size_t i, from = d->depth ? d->start[d->depth - 1] : 0;
    for (i = from; i < d->nkeys; i++) {
        size_t b = i ? d->key_end[i - 1] : 0;
        if (d->key_end[i] - b == k.len && (k.len == 0 || memcmp(d->pool + b, k.ptr, k.len) == 0)) {
            return true;
        }
    }
    if (d->nkeys < 512 && d->plen + k.len <= sizeof d->pool) {
        if (k.len > 0) {
            memcpy(d->pool + d->plen, k.ptr, k.len);
        }
        d->plen += k.len;
        d->key_end[d->nkeys++] = d->plen;
    }
    return false;
}

static bool tok_ok(const jpull_tok_t *t, core_str_t in, uint64_t prev) {
    static const char want[] = "{}[]\"\"?tfn";
    char c;
    if (t->overlong || t->offset >= in.len || (prev != UINT64_MAX && t->offset <= prev)) {
        return false;
    }
    c = in.ptr[t->offset];
    return t->kind == JP_NUMBER ? (c == '-' || (c >= '0' && c <= '9')) : c == want[t->kind];
}

static void track(dups_t *d, const jpull_tok_t *tok, scan_t *r) {
    if (tok->kind == JP_BEGIN_OBJ || tok->kind == JP_BEGIN_ARR) {
        d->start[d->depth++] = d->nkeys;
    } else if (tok->kind == JP_END_OBJ || tok->kind == JP_END_ARR) {
        d->nkeys = d->start[--d->depth];
        d->plen = d->nkeys ? d->key_end[d->nkeys - 1] : 0;
    } else if (tok->kind == JP_KEY && !r->dup && dup_key(d, tok->text)) {
        r->dup = true;
        r->dupoff = tok->offset;
    }
}

static const char TAGS[] = "{}[]KSNTFZ";

static void scan(core_str_t in, const jpull_limits_t *lim, scan_t *r) {
    static dups_t d;
    jpull_t p;
    jpull_tok_t tok;
    size_t guard;
    memset(r, 0, sizeof *r);
    r->prev = UINT64_MAX;
    memset(&d, 0, sizeof d);
    g_wn = 0;
    g_ws[0] = '\0';
    r->end = JP_ERROR;
    r->err = JPULL_E_ARG;
    if (!jpull_init(&p, g_scratch, sizeof g_scratch, lim) || jpull_next(&p, &tok) != JP_NEED_MORE ||
        !jpull_feed(&p, in, true)) {
        return;
    }
    for (guard = 0; guard < 100000u; guard++) {
        jpull_kind_t k = jpull_next(&p, &tok);
        if (k == JP_END || k == JP_ERROR || k == JP_NEED_MORE) {
            r->end = k;
            r->err = tok.err;
            r->off = tok.offset;
            return;
        }
        r->bad |= !tok_ok(&tok, in, r->prev);
        r->prev = tok.offset;
        track(&d, &tok, r);
        emit(g_ws, &g_wn, TAGS[k], k == JP_KEY || k == JP_STRING || k == JP_NUMBER ? &tok.text : NULL);
    }
}

typedef struct {
    const json_value_t *v;
    size_t i;
} frame_t;

static void emit_value(const json_value_t *v, frame_t *st, size_t *sp) {
    core_str_t s;
    switch (json_type(v)) {
    case JSON_OBJECT: emit(g_ds, &g_dn, '{', NULL); st[(*sp)++] = (frame_t){v, 0}; break;
    case JSON_ARRAY: emit(g_ds, &g_dn, '[', NULL); st[(*sp)++] = (frame_t){v, 0}; break;
    case JSON_STRING: (void)json_get_str(v, &s); emit(g_ds, &g_dn, 'S', &s); break;
    case JSON_NUMBER: (void)json_number_text(v, &s); emit(g_ds, &g_dn, 'N', &s); break;
    case JSON_NULL: emit(g_ds, &g_dn, 'Z', NULL); break;
    default: {
        bool b = false;
        (void)json_get_bool(v, &b);
        emit(g_ds, &g_dn, b ? 'T' : 'F', NULL);
    }
    }
}

static void walk(const json_value_t *root) {
    static frame_t st[JPULL_MAX_DEPTH + 2];
    size_t sp = 0;
    g_dn = 0;
    g_ds[0] = '\0';
    emit_value(root, st, &sp);
    while (sp > 0) {
        frame_t *f = &st[sp - 1];
        core_str_t key;
        if (f->i == json_len(f->v)) {
            emit(g_ds, &g_dn, json_type(f->v) == JSON_OBJECT ? '}' : ']', NULL);
            sp--;
            continue;
        }
        if (json_type(f->v) == JSON_OBJECT) {
            key = json_key_at(f->v, f->i);
            emit(g_ds, &g_dn, 'K', &key);
        }
        emit_value(json_at(f->v, f->i++), st, &sp);
    }
}

static bool differs(core_str_t in, const jpull_limits_t *jp, const json_limits_t *jd, char *why, size_t wcap) {
    scan_t r;
    const json_value_t *root = NULL;
    size_t off = 0;
    json_err_t e, want = JSON_OK;
    size_t want_off = 0;
    scan(in, jp, &r);
    if (!core_arena_init(&g_a, g_mem, sizeof g_mem)) {
        return true;
    }
    e = json_parse(&g_a, in, jd, &root, &off);
    if (r.dup) {
        want = JSON_E_SYNTAX;
        want_off = (size_t)r.dupoff;
    } else if (r.end != JP_END) {
        want = (json_err_t)r.err;
        want_off = (size_t)r.off;
    }
    if (r.bad || r.end == JP_NEED_MORE || (r.end == JP_ERROR && r.err == JPULL_OK) || e != want || (e != JSON_OK && off != want_off)) {
        (void)snprintf(why, wcap, "jdom=%d@%zu jpull=%d/%d@%llu dup=%d", (int)e, off, (int)r.end, (int)r.err,
                       (unsigned long long)r.off, (int)r.dup);
        return true;
    }
    if (e == JSON_OK) {
        walk(root);
        if (strcmp(g_ds, g_ws) != 0) {
            (void)snprintf(why, wcap, "stream differs: jdom=%.200s jpull=%.200s", g_ds, g_ws);
            return true;
        }
    }
    return false;
}

static void show(ctest_t *t, core_str_t in, const char *why) {
    static char shown[256];
    size_t i, n = 0;
    for (i = 0; i < in.len && n + 6 < sizeof shown; i++) {
        unsigned char c = (unsigned char)in.ptr[i];
        n += (size_t)snprintf(shown + n, 6, c >= 0x20 && c < 0x7f ? "%c" : "\\x%02x", c);
    }
    shown[n] = '\0';
    CHECK_EQ_STR(t, why, shown);   /* fails: prints the input and the first difference */
}

/* One input: differential against jdom, then chunk invariance (every split point, byte-wise). */
static void diff_one(ctest_t *t, core_str_t in, const jpull_limits_t *jp, const json_limits_t *jd) {
    static char why[512];
    cfg_t c = {sizeof g_scratch, jp, g_cuts, 0};
    size_t i, n = in.len < 512 ? in.len : 512;
    if (differs(in, jp, jd, why, sizeof why)) {
        if (g_bad++ < 5) {
            show(t, in, why);
        }
        return;
    }
    run(in, &c);
    (void)snprintf(g_ref, sizeof g_ref, "%s", g_tr);
    for (i = 1; i < n; i++) {
        g_cuts[0] = i;
        c.ncuts = 1;
        run(in, &c);
        if (strcmp(g_tr, g_ref) != 0 && g_bad++ < 5) {
            show(t, in, g_tr);
        }
    }
    for (i = 0; i < n; i++) {
        g_cuts[i] = i + 1;
    }
    c.ncuts = n;
    run(in, &c);
    if (strcmp(g_tr, g_ref) != 0 && g_bad++ < 5) {
        show(t, in, g_tr);
    }
}

static const core_str_t CORPUS[] = {
    S(""), S(" "),
    S("          \"Height\": 125,\n          \"Width\":  100\n      },\n      \"Animated\" : false,\n"),
    S("      \"IDs\": [116, 943, 234, 38793]\n    }\n}\n"),
    S("      \"Thumbnail\": {\n          \"Url\":    \"http://www.example.com/image/481989943\",\n"),
    S("     \"Address\":   \"\",\n     \"City\":      \"SAN FRANCISCO\",\n     \"State\":     \"CA\",\n"),
    S("     \"City\":      \"SUNNYVALE\",\n     \"State\":     \"CA\",\n     \"Zip\":       \"94085\",\n"),
    S("     \"Country\":   \"US\"\n  }\n]"),
    S("     \"Latitude\":  37.371991,\n     \"Longitude\": -122.026020,\n     \"Address\":   \"\",\n"),
    S("     \"Zip\":       \"94107\",\n     \"Country\":   \"US\"\n  },\n  {\n     \"precision\": \"zip\",\n"),
    S("  [ ]  "), S("  []"), S("  [] "), S("  \"abcd\""), S("  \n\t\r"), S("  \n\t\r^"), S("  x  "),
    S(" [ 1 , 2 , 3 ] "), S(" [ ] "), S(" \"s\" "), S(" \t\n\r1\r\n\t "), S(" ^"), S(" a"), S(" { \"a\" : 1 } "),
    S(" { \"a\" : [ 1 , 2 ] } "), S("#"), S("#c\n1"), S("'"), S("'1'"),
    S("'; in[1] = '\\'; in[2] = (char)b; in[3] = '"), S("'; in[1] = 'a'; in[2] = (char)b; in[3] = 'b'; in[4] = '"),
    S("'; in[1] = 'x'; in[2] = '"), S("'a'"), S("+1"), S(","), S(",\"key100\":0}"), S(",\"key99\":0}"),
    S(",\"s\":\""), S("-"), S("- 1"), S("-+1"), S("--1"), S("-.5"), S("-0"), S("-0."), S("-0.0"), S("-0.5"),
    S("-0.^"), S("-00"), S("-01"), S("-01e5"), S("-09"), S("-0^0"), S("-0^1"), S("-0^1e5"), S("-0^9"), S("-0e"),
    S("-0e0"), S("-0e^"), S("-1"), S("-1-1"), S("-1."), S("-1.5"), S("-1.5e-10"), S("-1.^"), S("-10"),
    S("-10000000000000000000"), S("-1000000000000000000000000000000000000000"), S("-123.0e+0"),
    S("-12345678901234567890.12345678901234567890e+123"), S("-18446744073709551615"), S("-18446744073709551616"),
    S("-1^-1"), S("-1e+"), S("-1e+^"), S("-1e-0"), S("-2147483648"), S("-2147483649"), S("-4294967296"), S("-5^f"),
    S("-5f"), S("-9"), S("-9223372036854775807"), S("-9223372036854775808"), S("-9223372036854775809"),
    S("-9223372036854775810"), S("-99999999999999999999"), S("-Infinity"), S("-NaN"), S("-\n1"), S("-]"), S("-^"),
    S("-^ 1"), S("-^+1"), S("-^-1"), S("-^.5"), S("-^Infinity"), S("-^NaN"), S("-^\n1"), S("-^]"), S("-^a"),
    S("-^e5"), S("-^x"), S("-a"), S("-e5"), S("-x"), S(".5"), S("/"), S("// c\n1"), S("0"), S("0."), S("0.0"),
    S("0.000001"), S("0.0e0"), S("0.10"), S("0.5"), S("0.5."), S("0.5^."), S("0.5e1."), S("0.5e1^."), S("0.^"),
    S("00"), S("00.5"), S("001"), S("01"), S("01.5"), S("0123456789ABCDEFGHIJ"), S("0123456789abcdefABCDEF"), S("07"),
    S("09"), S("0E0"), S("0^0"), S("0^0.5"), S("0^01"), S("0^1"), S("0^1.5"), S("0^7"), S("0^9"), S("0^x10"),
    S("0^x1F"), S("0e"), S("0e0"), S("0e^"), S("0x10"), S("0x1F"), S("1"), S("1 "), S("1 // comment"), S("1 2"),
    S("1 \xff"), S("1 ^// comment"), S("1 ^2"), S("1 ^\xff"), S("1+1"), S("1,"), S("1-1"), S("1."), S("1. "),
    S("1.+1"), S("1.-"), S("1..5"), S("1.0"), S("1.000000000000000000001"), S("1.5"), S("1.5."), S("1.5.2"),
    S("1.50"), S("1.5E+"), S("1.5E+^"), S("1.5E-3"), S("1.5E-7"), S("1.5E5"), S("1.5^."), S("1.5^.2"), S("1.5e"),
    S("1.5e+7"), S("1.5e3"), S("1.5e5"), S("1.5e^"), S("1.E5"), S("1.\""), S("1.^"), S("1.^ "), S("1.^+1"), S("1.^-"),
    S("1.^.5"), S("1.^E5"), S("1.^\""), S("1.^e1"), S("1.^e5"), S("1.^x"), S("1.e1"), S("1.e5"), S("1.x"), S("10"),
    S("10.25"), S("100"), S("10000000000000000000"), S("1000000000000000000000000000000000000000"), S("100e-2"),
    S("12.50e-1"), S("123"), S("123.456e789"), S("12345."), S("12345.^"), S("123456789012"), S("1234567890123"),
    S("1234567890123456789"), S("12345678901234567890.5"), S("123456789012345678901234567890"), S("123^abc"),
    S("123abc"), S("18446744073709551614"), S("18446744073709551615"), S("18446744073709551616"),
    S("18446744073709551617"), S("18446744073709551625"), S("18446744073709551626"), S("19999999999999999999"),
    S("1:"), S("1E"), S("1E+"), S("1E+2"), S("1E+^"), S("1E-"), S("1E-2"), S("1E-5"), S("1E-^"), S("1E2"), S("1E5"),
    S("1E^"), S("1\f"), S("1\n^x"), S("1\nx"), S("1\v"), S("1\xc2\xa0"), S("1]"), S("1^+1"), S("1^,"), S("1^-1"),
    S("1^:"), S("1^\f"), S("1^\v"), S("1^\xc2\xa0"), S("1^]"), S("1^_000"), S("1^a"), S("1^x"), S("1^}"), S("1_000"),
    S("1a"), S("1e"), S("1e "), S("1e+"), S("1e++"), S("1e+-"), S("1e+2"), S("1e+5"), S("1e+^"), S("1e+^+"),
    S("1e+^-"), S("1e+^e5"), S("1e+^x"), S("1e+e5"), S("1e+x"), S("1e-"), S("1e-+"), S("1e--"), S("1e-07"), S("1e-2"),
    S("1e-^"), S("1e-^+"), S("1e-^-"), S("1e-^x"), S("1e-x"), S("1e."), S("1e0"), S("1e2"), S("1e5"), S("1e5+"),
    S("1e5.5"), S("1e5E"), S("1e5^+"), S("1e5^.5"), S("1e5^E"), S("1e5^e"), S("1e5e"), S("1e999999999999"), S("1e^"),
    S("1e^ "), S("1e^."), S("1e^e5"), S("1e^x"), S("1ee5"), S("1ex"), S("1x"), S("1}"), S("20000000000000000000"),
    S("2147483647"), S("2147483648"), S("255"), S("256"), S("28446744073709551615"), S("2]"),
    S("3.14159265358979323846264338327950288"), S("36893488147419103232"), S("42"), S("4294967295"), S("4294967296"),
    S("5e00"), S("65535"), S("65536"), S("7"), S("77"), S("9"), S("9223372036854775806"), S("9223372036854775807"),
    S("9223372036854775808"), S("92233720368547758080"), S("9223372036854775809"), S("99"), S("99999999999999999999"),
    S(":"), S("@"), S("@@@"), S("@@@@@"), S("A"), S("AB"), S("AB\xc3\xa9"), S("A\xc3\xa9"), S("A\xe2\x82\xac"),
    S("A\xf0\x9f\x98\x80"), S("Aa"), S("BB"), S("E5"), S("FALSE"), S("False"), S("Inf"), S("Infinity"), S("NULL"),
    S("NaN"), S("None"), S("Null"), S("TRUE"), S("True"), S("["), S("[ - ]"), S("[ -^ ]"), S("[ 1 "),
    S("[ 1 ,\t2\n,\r3 ]"), S("[ 1 ^"), S("[ []]"), S("['a']"), S("[+1]"), S("[,1]"), S("[,]"), S("[-,1]"), S("[--]"),
    S("[-.5]"), S("[-07]"), S("[-0^7]"), S("[-5,{\"x\":18446744073709551615},[7]]"), S("[-\"1\"]"), S("[-]"),
    S("[-^,1]"), S("[-^-]"), S("[-^.5]"), S("[-^\"1\"]"), S("[-^]"), S("[-^x]"), S("[-x]"), S("[.5]"),
    S("[0,-1,10,-10,100]"), S("[0,0,0,0,0,0,0,0,0,0]"), S("[0,0,0,0,0,0,0,0,0]"), S("[0,0.5,-0,0e1,0E-1]"),
    S("[0. ]"), S("[0.5]"), S("[0.]"), S("[0.^ ]"), S("[0.^]"), S("[00,0]"), S("[00]"), S("[01]"), S("[0]"),
    S("[0^0,0]"), S("[0^0]"), S("[0^1]"), S("[0^x10]"), S("[0x10]"), S("[1"), S("[1 , ]"), S("[1 , ^]"),
    S("[1 // c\n]"), S("[1 2]"), S("[1 ^// c\n]"), S("[1 ^2]"), S("[1,"), S("[1, 2]"), S("[1,+2]"), S("[1,+]"),
    S("[1,,2]"), S("[1,,]"), S("[1,-]"), S("[1,-^]"), S("[1,// c\n2]"), S("[1,02]"), S("[1,0^2]"), S("[1,2"),
    S("[1,2 "), S("[1,2 ^"), S("[1,2,,]"), S("[1,2,3"), S("[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20]"),
    S("[1,2,3,4,5]"), S("[1,2,3,4]"), S("[1,2,3]"), S("[1,2,3^"), S("[1,2,]"), S("[1,2,^,]"), S("[1,2,^]"),
    S("[1,2]"), S("[1,2] "), S("[1,2]  "), S("[1,2]\x0b"), S("[1,2]^\x0b"), S("[1,2^"), S("[1,2^}"), S("[1,2}"),
    S("[1,[2,]]"), S("[1,[2,^]]"), S("[1,[2],]"), S("[1,[2],^]"), S("[1,[2]]"), S("[1,\"\xc3\"]"), S("[1,\"^\xc3\"]"),
    S("[1,\"a\",true,null,[],{}]"), S("[1,\v"), S("[1,]"), S("[1,^"), S("[1,^+2]"), S("[1,^,2]"), S("[1,^,]"),
    S("[1,^// c\n2]"), S("[1,^\v"), S("[1,^]"), S("[1,true,null,[],{}]"), S("[1,x]"), S("[1,{\"y\":\"z\"},[]]"),
    S("[1.,2]"), S("[1.0,0.0,1.5e1]"), S("[1.5"), S("[1.5.5]"), S("[1.5^.5]"), S("[1.]"), S("[1.^,2]"), S("[1.^]"),
    S("[12]"), S("[1:2]"), S("[1;2]"), S("[1E]"), S("[1E^]"), S("[1]"), S("[1] "), S("[1] 2"), S("[1] [2]"),
    S("[1] ^"), S("[1] ^2"), S("[1] ^[2]"), S("[1][2]"), S("[1]]"), S("[1]^[2]"), S("[1]^]"), S("[1^"), S("[1^:2]"),
    S("[1^;2]"), S("[1^_0]"), S("[1^x]"), S("[1^}"), S("[1_0]"), S("[1e+]"), S("[1e+^]"), S("[1e,2]"),
    S("[1e0,1E0,1e-0,0.0,-0.0,0e0]"), S("[1e5]"), S("[1e]"), S("[1e^,2]"), S("[1e^]"), S("[1x]"), S("[1}"), S("[5]"),
    S("[Infinity]"), S("[NaN]"), S("[[ garbage"), S("[[1,2],[3,4],[[5],[6]]]"), S("[[1,2],[3]]"), S("[[1,2][3]]"),
    S("[[1,2]^[3]]"), S("[[1]"), S("[[1],[2,3],[],[4,5,6]]"), S("[[1],[2],[3]]"), S("[[1],[2]]"), S("[[1],[[2]]]"),
    S("[[1]]"), S("[[1]^"), S("[[["), S("[[[ garbage"), S("[[[1]],[[1]],[[1]]]"), S("[[[1]],[[1]]]"), S("[[[["),
    S("[[[[1]]]]"), S("[[[[[["), S("[[[[[[[[[["), S("[[\"a\"],{\"k\":[\"abcd\"]}]"), S("[[]"), S("[[],[[]],{}]"),
    S("[[],[],[],[],[]]"), S("[[],[],[],[]]"), S("[[],[],[]]"), S("[[],[]]"), S("[[],]"), S("[[],^]"), S("[[]]"),
    S("[[]]]"), S("[[]]^]"), S("[[]^"), S("[\"\",\"\"]"), S("[\"\",\"a\"]"), S("[\"\\^x\"]"), S("[\"\\u12\"]"),
    S("[\"\\u12^\"]"), S("[\"\\uD83D\\xDE00\"]"), S("[\"\\u^zzzz\"]"), S("[\"\\ud800\"]"), S("[\"\\ud800\\u0041\"]"),
    S("[\"\\ud800\\udc00\"]"), S("[\"\\ud83d\\ude00\\udc00\"]"), S("[\"\\ud83d\\ude00^\\udc00\"]"),
    S("[\"\\udbff\"]"), S("[\"\\udc00\"]"), S("[\"\\udfff\"]"), S("[\"\\uzzzz\"]"), S("[\"\\x\"]"), S("[\"\t\"]"),
    S("[\"\xc0\xaf\"]"), S("[\"\xe2\x82\"]"), S("[\"\xed\xa0\x80\"]"), S("[\"\xf0\x90\x80\x80\"]"),
    S("[\"\xf4\x90\x80\x80\"]"), S("[\"\xff\"]"), S("[\"^\\ud800\"]"), S("[\"^\\ud800\\u0041\"]"),
    S("[\"^\\udbff\"]"), S("[\"^\\udc00\"]"), S("[\"^\\udfff\"]"), S("[\"^\t\"]"), S("[\"^\xc0\xaf\"]"),
    S("[\"^\xe2\x82\"]"), S("[\"^\xed\xa0\x80\"]"), S("[\"^\xf4\x90\x80\x80\"]"), S("[\"^\xff\"]"), S("[\"a\""),
    S("[\"a\" \"b\"]"), S("[\"a\" ^\"b\"]"), S("[\"a\",]"), S("[\"a\",^]"), S("[\"a\":1]"), S("[\"a\"\"b\"]"),
    S("[\"a\"]^x"), S("[\"a\"]x"), S("[\"a\"^"), S("[\"a\"^:1]"), S("[\"a\"^\"b\"]"), S("[\"a\\\"b\",\"c\\\\d\"]"),
    S("[\"a\nb\"]"), S("[\"a\xc3\"]"), S("[\"a^\nb\"]"), S("[\"a^\xc3\"]"), S("[\"abc"),
    S("[\"abc\",\"abc\",\"abc\"]"), S("[\"abc\",\"abcd\"]"), S("[\"abc\",{\"k\":7}]"), S("[\"abc\xf0\x9f\x98\x80\""),
    S("[\"abc^"), S("[\"second\"]"), S("[\"x\",\"\\udc00\"]"), S("[\"x\",\"\n\"]"), S("[\"x\",\"^\\udc00\"]"),
    S("[\"x\",\"^\n\"]"), S("[\"xyz\",123456789012,\"abcdefghijklmnop\"]"), S("[\f]"),
    S("[\n  {\n     \"precision\": \"zip\",\n     \"Latitude\":  37.7668,\n     \"Longitude\": -122.3959,\n"),
    S("[\n]"), S("[\xc3\xa9]"), S("[]"), S("[] "), S("[][]"), S("[]\x01"), S("[]]"), S("[]^[]"), S("[]^\x01"),
    S("[]^]"), S("[]^x"), S("[]x"), S("[^"), S("[^'a']"), S("[^+1]"), S("[^,1]"), S("[^,]"), S("[^.5]"),
    S("[^Infinity]"), S("[^NaN]"), S("[^\f]"), S("[^\xc3\xa9]"), S("[^`a`]"), S("[^undefined]"), S("[^}"), S("[`a`]"),
    S("[fals]"), S("[fals^]"), S("[nul1]"), S("[nul]"), S("[nul^1]"), S("[nul^]"), S("[null,null]"), S("[null^null]"),
    S("[nullnull]"), S("[t ]"), S("[t^ ]"), S("[tru,1]"), S("[tru]"), S("[tru^,1]"), S("[tru^]"), S("[true ^false]"),
    S("[true false]"), S("[true,\"s\",12]"), S("[true,false,true]"), S("[true]"), S("[true^e]"), S("[true^false]"),
    S("[true^x]"), S("[truee]"), S("[truefalse]"), S("[truex]"), S("[undefined]"), S("[{\"a\":1,\"a\":2}]"),
    S("[{\"a\":1,^\"a\":2}]"), S("[{\"a\":1]"), S("[{\"a\":1^]"), S("[{\"a\":1},{\"a\":2}]"),
    S("[{\"a\":[{\"a\":0}]}]"),
    S("[{\"precision\":\"zip\",\"Latitude\":37.7668,\"Longitude\":-122.3959,\"Address\":\"\",\"City\":"), S("[{}]"),
    S("[}"), S("\""), S("\"  x  \""), S("\" \""), S("\"/\""), S("\"000000\":1}"), S("\":1}"), S("\"A\""),
    S("\"A\xc3\xa9\""), S("\"CA\",\"Zip\":\"94085\",\"Country\":\"US\"}]"), S("\"Hello world!\""),
    S("\"IDs\":[116,943,234,38793]}}"),
    S("\"Latitude\":37.371991,\"Longitude\":-122.026020,\"Address\":\"\",\"City\":\"SUNNYVALE\",\"State\":"),
    S("\"SAN FRANCISCO\",\"State\":\"CA\",\"Zip\":\"94107\",\"Country\":\"US\"},{\"precision\":\"zip\","), S("\"\""),
};

static void t_corpus_a(ctest_t *t) {
    size_t i;
    for (i = 0; i < NELEM(CORPUS); i++) {
        diff_one(t, CORPUS[i], NULL, NULL);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

CTEST_SUITE("diff_corpus_a", {"corpus_a", t_corpus_a})
