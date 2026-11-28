/* Tests for jpull.h: differential against jdom over enumerated inputs (every short string over a structural
 * alphabet and over a string-content alphabet, with depth and max_string limits, and single-byte insertions,
 * replacements, deletions and truncations of valid documents): same accept/reject, error code, offset and token stream,
 * and chunk invariance on a sample. Repeated keys are covered in schema_diff_test. Public header only. */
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
static size_t g_wn, g_dn, g_cuts[512], g_bad, g_inv_every = 1, g_count;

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
    if (g_count++ % g_inv_every != 0) {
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

/* Every string over `alpha` of length 0..maxlen, appended to `prefix`, through diff_one. */
static void enumerate(ctest_t *t, const char *prefix, const unsigned char *alpha, size_t na, size_t maxlen,
                      const jpull_limits_t *jp, const json_limits_t *jd) {
    char buf[32];
    size_t idx[8], plen = strlen(prefix), len, i;
    for (len = 0; len <= maxlen; len++) {
        memset(idx, 0, sizeof idx);
        for (;;) {
            memcpy(buf, prefix, plen);
            for (i = 0; i < len; i++) {
                buf[plen + i] = (char)alpha[idx[i]];
            }
            diff_one(t, (core_str_t){buf, plen + len}, jp, jd);
            for (i = 0; i < len && ++idx[i] == na; i++) {
                idx[i] = 0;
            }
            if (i == len) {
                break;
            }
        }
    }
}

static const unsigned char STRUCT12[] = {'[', ']', '{', '}', ',', ':', '"', '1', '-', '.', 'e', ' '};
static const unsigned char STRUCT8[] = {'[', ']', '{', '}', ',', ':', '"', '1'};
static const unsigned char STR12[] = {'\\', 'u', '0', 'd', '8', 'c', 'f', '"', 'n', 0x01, 0xc3, 0xa9};
static const unsigned char STR8[] = {'\\', 'u', '0', '1', '"', 'n', 0xc3, 0xa9};

static void t_structure_alphabet(ctest_t *t) {
    g_inv_every = 16;
    enumerate(t, "", STRUCT12, NELEM(STRUCT12), 4, NULL, NULL);
    CHECK_EQ_U64(t, g_bad, 0);
}

static void t_depth_limits(ctest_t *t) {
    size_t d;
    g_inv_every = 64;
    for (d = 0; d <= 2; d++) {
        jpull_limits_t jp = {d, SIZE_MAX, false};
        json_limits_t jd = json_limits_default();
        jd.max_depth = d;
        enumerate(t, "", STRUCT8, NELEM(STRUCT8), 5, &jp, &jd);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

static void t_string_alphabet(ctest_t *t) {
    g_inv_every = 16;
    enumerate(t, "\"", STR12, NELEM(STR12), 4, NULL, NULL);
    enumerate(t, "{\"", STR12, NELEM(STR12), 3, NULL, NULL);
    enumerate(t, "[\"a", STR8, NELEM(STR8), 4, NULL, NULL);
    CHECK_EQ_U64(t, g_bad, 0);
}

static void t_max_string(ctest_t *t) {
    size_t m;
    g_inv_every = 64;
    for (m = 0; m <= 2; m++) {
        jpull_limits_t jp = {JPULL_MAX_DEPTH, m, false};
        json_limits_t jd = json_limits_default();
        jd.max_string = m;
        enumerate(t, "\"", STR8, NELEM(STR8), 5, &jp, &jd);
        enumerate(t, "{\"", STR8, NELEM(STR8), 3, &jp, &jd);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

/* Bytes worth trying everywhere: structure, digits, letters, escapes, controls, every UTF-8 role. */
static const unsigned char MUT[] = {0x00, 0x01, 0x09, 0x0a, 0x0d, 0x1f, ' ', '"', '+', ',', '-', '.', '/', '0', '1', '9',
                                    ':', 'E', 'a', 'e', 'f', 'l', 'n', 'r', 's', 't', 'u', 'x', '[', '\\', ']', 'b', '{', '}',
                                    0x7f, 0x80, 0xbf, 0xc0, 0xc2, 0xc3, 0xe0, 0xe2, 0xed, 0xf0, 0xf4, 0xf8, 0xff};

static void mutate_one(ctest_t *t, core_str_t base) {
    char buf[128];
    size_t pos, b;
    for (pos = 0; pos <= base.len; pos++) {
        for (b = 0; b < NELEM(MUT); b++) {
            memcpy(buf, base.ptr, pos);                      /* insert MUT[b] before pos */
            buf[pos] = (char)MUT[b];
            memcpy(buf + pos + 1, base.ptr + pos, base.len - pos);
            diff_one(t, (core_str_t){buf, base.len + 1}, NULL, NULL);
            if (pos < base.len) {                            /* replace the byte at pos */
                memcpy(buf, base.ptr, base.len);
                buf[pos] = (char)MUT[b];
                diff_one(t, (core_str_t){buf, base.len}, NULL, NULL);
            }
        }
        if (pos < base.len) {                                /* delete the byte at pos */
            memcpy(buf, base.ptr, pos);
            memcpy(buf + pos, base.ptr + pos + 1, base.len - pos - 1);
            diff_one(t, (core_str_t){buf, base.len - 1}, NULL, NULL);
        }
        if (pos > 0) {                                       /* truncate to pos bytes */
            diff_one(t, (core_str_t){base.ptr, pos}, NULL, NULL);
        }
    }
}

static void t_byte_mutations(ctest_t *t) {
    static const core_str_t bases[] = {
        S("{\"a\":[1,-2.5e+3,true,false,null,\"s\\u00e9\"]}"), S("\"\\ud83d\\ude00\\n\xc3\xa9\xe2\x82\xac\""),
        S("[0.5e-3, 10 ]"), S("{\"k\":{\"k2\":[]}}"), S("[true,false,null]"), S(" -0 "),
    };
    size_t i;
    g_inv_every = 8;
    for (i = 0; i < NELEM(bases); i++) {
        mutate_one(t, bases[i]);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

CTEST_SUITE("diff_enum",
    {"structure_alphabet", t_structure_alphabet},
    {"depth_limits", t_depth_limits},
    {"string_alphabet", t_string_alphabet},
    {"max_string", t_max_string},
    {"byte_mutations", t_byte_mutations})
