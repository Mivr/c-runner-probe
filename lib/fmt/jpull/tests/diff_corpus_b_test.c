/* Tests for jpull.h: differential against jdom over the string literals of jdom's own tests (part b of 3; each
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
    S("\"\\"), S("\"\\ \""), S("\"\\'\""), S("\"\\/\""), S("\"\\0\""), S("\"\\<\""), S("\"\\B\""), S("\"\\N\""),
    S("\"\\U0041\""), S("\"\\\""), S("\"\\\"\""), S("\"\\\"\\\"\""), S("\"\\\"^"), S("\"\\\\\""), S("\"\\\\\\\"\""),
    S("\"\\\\n\""), S("\"\\\x7f\""), S("\"\\\xc3\xa9\""), S("\"\\^"), S("\"\\^ \""), S("\"\\^'\""), S("\"\\^0\""),
    S("\"\\^<\""), S("\"\\^B\""), S("\"\\^N\""), S("\"\\^U0041\""), S("\"\\^\x7f\""), S("\"\\^\xc3\xa9\""),
    S("\"\\^a\""), S("\"\\^e\""), S("\"\\^v\""), S("\"\\^x\""), S("\"\\^z\""), S("\"\\a\""), S("\"\\b\""),
    S("\"\\e\""), S("\"\\f\""), S("\"\\n\""), S("\"\\n\\^q\""), S("\"\\n\\n\""), S("\"\\n\\n\\n\""), S("\"\\n\\q\""),
    S("\"\\r\""), S("\"\\t\""), S("\"\\t\\r\\b\\f\""), S("\"\\u"), S("\"\\u0000\""), S("\"\\u0000\\u0000\""),
    S("\"\\u0009\\u000d\\u0008\\u000c\""), S("\"\\u000a\""), S("\"\\u001F\""), S("\"\\u001f\""), S("\"\\u0020\""),
    S("\"\\u0022\""), S("\"\\u0041\""), S("\"\\u0041\\u0042\""), S("\"\\u0041\\udc00\""), S("\"\\u0041^\\udc00\""),
    S("\"\\u004\""), S("\"\\u004^\""), S("\"\\u005C\""), S("\"\\u005c\""), S("\"\\u007e\""), S("\"\\u007f\""),
    S("\"\\u0080\""), S("\"\\u00E9\""), S("\"\\u00e9\""), S("\"\\u00e9\\ud83d\\ude00\""), S("\"\\u00e9\xc0\""),
    S("\"\\u00e9^\xc0\""), S("\"\\u00ff\""), S("\"\\u0100\""), S("\"\\u0123\""), S("\"\\u07ff\""), S("\"\\u0800\""),
    S("\"\\u12"), S("\"\\u123"), S("\"\\u123\""), S("\"\\u123^"), S("\"\\u123^\""), S("\"\\u12\""), S("\"\\u12^"),
    S("\"\\u12^\""), S("\"\\u12aB\""), S("\"\\u1\""), S("\"\\u1^\""), S("\"\\u2028\""), S("\"\\u20ac\""),
    S("\"\\uD7FF\""), S("\"\\uD800\""), S("\"\\uD800\\uDC00\""), S("\"\\uD834\\uDD1E\""), S("\"\\uD83D"),
    S("\"\\uD83D uDE00\""), S("\"\\uD83D\""), S("\"\\uD83D\\/DE00\""), S("\"\\uD83D\\UDE00\""),
    S("\"\\uD83D\\XDE00\""), S("\"\\uD83D\\\"DE00\""), S("\"\\uD83D\\\\DE00\""), S("\"\\uD83D\\\\uDE00\""),
    S("\"\\uD83D\\nDE00\""), S("\"\\uD83D\\u0041\""), S("\"\\uD83D\\uDBFF\""), S("\"\\uD83D\\uDE00\""),
    S("\"\\uD83D\\uDE00\\uD83D\\uDE00\""), S("\"\\uD83D\\ude00\""), S("\"\\uD83D\\xDE00\""), S("\"\\uD83DuDE00\""),
    S("\"\\uD83DxuDE00\""), S("\"\\uDBFF\\uDFFF\""), S("\"\\uDE00\""), S("\"\\uDE00\\uD83D\""), S("\"\\uDFFF\""),
    S("\"\\uE000\""), S("\"\\uFFFF\""), S("\"\\u\""), S("\"\\u^"), S("\"\\u^\""), S("\"\\ud000\""), S("\"\\ud7ff\""),
    S("\"\\ud800\""), S("\"\\ud800\\\"\""), S("\"\\ud800\\\\\""), S("\"\\ud800\\\\ude00\""), S("\"\\ud800\\n\""),
    S("\"\\ud800\\u0041\""), S("\"\\ud800\\ud7ff\""), S("\"\\ud800\\ud800\""), S("\"\\ud800\\udbff\""),
    S("\"\\ud800\\udc00\""), S("\"\\ud800\\udc00\\u0041\""), S("\"\\ud800\\udfff\""), S("\"\\ud800\\ue000\""),
    S("\"\\ud800abc\""), S("\"\\ud800xudc00\""), S("\"\\ud83d\""), S("\"\\ud83d\\u12G4\""), S("\"\\ud83d\\u12\""),
    S("\"\\ud83d\\uDE0\""), S("\"\\ud83d\\uZZZZ\""), S("\"\\ud83d\\u\""), S("\"\\ud83d\\ude00\""),
    S("\"\\ud83d\\ude00\\ud83d\""), S("\"\\ud83d\\ude00\\ud83d\\ude00\""), S("\"\\ud83d\\ude00\\ud83d\\uzzzz\""),
    S("\"\\ud83d\\ude00\\ude00\""), S("\"\\ud83d\\ude00^\\ud83d\""), S("\"\\ud83d\\ude00^\\ude00\""),
    S("\"\\ud83d\\ude00a\""), S("\"\\ud83d\\ude0g\""), S("\"\\ud83d\\xde00\""), S("\"\\udbff\""),
    S("\"\\udbff\\u0000\""), S("\"\\udbff\\udc00\""), S("\"\\udbff\\udfff\""), S("\"\\udbff\\xdfff\""),
    S("\"\\udc00\""), S("\"\\udc00\\ud800\""), S("\"\\udc00\\udc00\""), S("\"\\udfff\""), S("\"\\udfff\\udfff\""),
    S("\"\\ue000\""), S("\"\\ufffd\""), S("\"\\ufffe\""), S("\"\\uffff\""), S("\"\\v\""), S("\"\\x\""), S("\"\\z\""),
    S("\"\r\""), S("\"\x7f\""), S("\"\x80\""), S("\"\xbf\""), S("\"\xc0\x80\""), S("\"\xc1\xbf\""), S("\"\xc2\x80\""),
    S("\"\xc3"), S("\"\xc3\""), S("\"\xc3\x41\""), S("\"\xc3\xa9"), S("\"\xc3\xa9\""), S("\"\xc3\xa9\xa9\""),
    S("\"\xc3\xa9\xc3\xa9\x80\""), S("\"\xc3\xa9\xc3\xa9^\x80\""), S("\"\xc3\xa9^"), S("\"\xc3\xa9^\xa9\""),
    S("\"\xc3\xc3\xa9\""), S("\"\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82\""), S("\"\xdf\xbf\""),
    S("\"\xe0\x80\x80\""), S("\"\xe0\x9f\xbf\""), S("\"\xe0\xa0\x80\""), S("\"\xe2\x41\x82\""), S("\"\xe2\x80\xa8\""),
    S("\"\xe2\x82\""), S("\"\xe2\x82\"\""), S("\"\xe2\x82\x41\""), S("\"\xe2\x82\x7f\""), S("\"\xe2\x82\x80\""),
    S("\"\xe2\x82\xac\""), S("\"\xe2\x82\xbf\""), S("\"\xe2\x82\xc0\""), S("\"\xe2\x82\xc1\""),
    S("\"\xe2\x82\xe2\x82\xac\""), S("\"\xe2\x82\xff\""), S("\"\xed\x9f\xbf\""), S("\"\xed\xa0\x80\""),
    S("\"\xed\xa0\x80\xed\xb0\x80\""), S("\"\xed\xbf\xbf\""), S("\"\xee\x80\x80\""), S("\"\xef\xbf\xbf\""),
    S("\"\xf0\x41\x80\x80\""), S("\"\xf0\x80\x80\x80\""), S("\"\xf0\x8f\xbf\xbf\""), S("\"\xf0\x90\x7f\x80\""),
    S("\"\xf0\x90\x80\x7f\""), S("\"\xf0\x90\x80\x80\""), S("\"\xf0\x90\x80\xc0\""), S("\"\xf0\x90\xbf\xbf\""),
    S("\"\xf0\x90\xc0\x80\""), S("\"\xf0\x9d\x84\x9e\""), S("\"\xf0\x9f\x41\x80\""), S("\"\xf0\x9f\x98"),
    S("\"\xf0\x9f\x98\""), S("\"\xf0\x9f\x98\x80\""), S("\"\xf0\x9f\x98\x80\xf0\x9f\x98\x80\""),
    S("\"\xf1\x80\x80\xff\""), S("\"\xf4\x8f\xbf\xbf\""), S("\"\xf4\x8f\xbf\xc0\""), S("\"\xf4\x90\x80\x80\""),
    S("\"\xf5\x80\x80\x80\""), S("\"\xf8\x88\x80\x80\x80\""), S("\"\xfe\""), S("\"\xff\""), S("\"\xff\xff\xff\""),
    S("\"^"), S("\"^\\uD800\""), S("\"^\\uDFFF\""), S("\"^\\ud800\""), S("\"^\\ud800\\\"\""), S("\"^\\ud800\\\\\""),
    S("\"^\\ud800\\\\ude00\""), S("\"^\\ud800\\n\""), S("\"^\\ud800\\u0041\""), S("\"^\\ud800\\ud7ff\""),
    S("\"^\\ud800\\ud800\""), S("\"^\\ud800\\udbff\""), S("\"^\\ud800\\ue000\""), S("\"^\\ud800abc\""),
    S("\"^\\ud83d\""), S("\"^\\udbff\""), S("\"^\\udbff\\u0000\""), S("\"^\\udc00\""), S("\"^\\udc00\\ud800\""),
    S("\"^\\udc00\\udc00\""), S("\"^\\udfff\""), S("\"^\\udfff\\udfff\""), S("\"^\r\""), S("\"^\x80\""),
    S("\"^\xbf\""), S("\"^\xc0\x80\""), S("\"^\xc1\xbf\""), S("\"^\xc3"), S("\"^\xc3\""), S("\"^\xc3\x41\""),
    S("\"^\xc3\xc3\xa9\""), S("\"^\xe0\x80\x80\""), S("\"^\xe0\x9f\xbf\""), S("\"^\xe2\x41\x82\""),
    S("\"^\xe2\x82\""), S("\"^\xe2\x82\x41\""), S("\"^\xe2\x82\xe2\x82\xac\""), S("\"^\xed\xa0\x80\""),
    S("\"^\xed\xa0\x80\xed\xb0\x80\""), S("\"^\xed\xbf\xbf\""), S("\"^\xf0\x41\x80\x80\""),
    S("\"^\xf0\x80\x80\x80\""), S("\"^\xf0\x8f\xbf\xbf\""), S("\"^\xf0\x9f\x41\x80\""), S("\"^\xf0\x9f\x98"),
    S("\"^\xf0\x9f\x98\""), S("\"^\xf4\x90\x80\x80\""), S("\"^\xf5\x80\x80\x80\""), S("\"^\xf8\x88\x80\x80\x80\""),
    S("\"^\xfe\""), S("\"^\xff\""), S("\"a"), S("\"a b\""), S("\"a\""), S("\"a\" ,"), S("\"a\" ^,"), S("\"a\"\"b\""),
    S("\"a\"\n"), S("\"a\"^\"b\""), S("\"a\"^b"), S("\"a\"b"), S("\"a\\^qb\""), S("\"a\\n\xc0\""), S("\"a\\n^\xc0\""),
    S("\"a\\nb\""), S("\"a\\qb\""), S("\"a\\u0000b\""), S("\"a\\u00e9\\ud83d\\ude00\\n"), S("\"a\\u00e9b\""),
    S("\"a\\uD83D\\uDE00b\""), S("\"a\\ud800b\""), S("\"a\\ud83d\\ude00b\""), S("\"a\\udc00b\""), S("\"a\x7f"),
    S("\"a\xc3\xa9"), S("\"a^"), S("\"a^\\ud800b\""), S("\"a^\\udc00b\""), S("\"ab\\uD83D\\xDE00\""),
    S("\"ab\\uD83DxuDE00\""), S("\"ab\\udbff\\uzzzz\""), S("\"ab\xc3\""), S("\"ab\xc3\xa9\""),
    S("\"ab\xe2\x82\xac\""), S("\"ab\xff\""), S("\"ab^\xc3\""), S("\"ab^\xff\""), S("\"abc"), S("\"abc\""),
    S("\"abc\\\\"), S("\"abc\\\\\""), S("\"abc\\\\^"), S("\"abc\\u00e"), S("\"abc\\u00e^"), S("\"abc^"),
    S("\"abcd\""), S("\"abcde\""), S("\"abcdefghijklmnopqrstuvwxyz0123456789\""), S("\"hell\xc3\xa9\""),
    S("\"hello world\""), S("\"hello\""), S("\"hi\""),
    S("\"http://www.example.com/image/481989943\",\"Height\":125,\"Width\":100},\"Animated\":false,"), S("\"n\":"),
    S("\"n\":0"), S("\"s\""), S("\"x\\\"y\\\\z\\/w\""), S("\"x\xe2\x82"), S("\"x^\xe2\x82"), S("\"{}[]:,\""),
    S("\"}"), S("\0"), S("\0\0"), S("\\"), S("\\\""), S("\\n"), S("\\n\\u00e9\\ud83d\\ude00\\\\\\\""),
    S("\\u000a\xc3\xa9\xf0\x9f\x98\x80\\\\\\\""), S("\\u000aabcdefgh"), S("\b"), S("\f"), S("\n"), S("\n\n"),
    S("\n\t[\r\n1\r\n]\n"), S("\n\xc3\xa9\xf0\x9f\x98\x80\\\""), S("\n^"), S("\nabcdefgh"), S("\n{\n}\n"), S("\r"),
    S("\r\n"), S("\r\n^"), S("\t"), S("\t\n\r [\t1\n,\r2 ]"), S("\t^"), S("\ttrue"), S("\v"), S("\x1c"), S("\x1f"),
    S("\x7f"), S("\x85"), S("\xc2\x80"), S("\xc2\xa0"), S("\xc3\xa9"),
    S("\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\xef\xbf\xbf\xf4\x8f\xbf\xbf"), S("\xc3\xbf"), S("\xc4\x80"),
    S("\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82"), S("\xdf\xbf"), S("\xe0\xa0\x80"), S("\xe1\x8a\xab"),
    S("\xe2\x80\x83"), S("\xe2\x82\xac"), S("\xed\x80\x80"), S("\xed\x9f\xbf"), S("\xee\x80\x80"), S("\xef\xbb\xbf"),
    S("\xef\xbb\xbf[]"), S("\xef\xbf\xbd"), S("\xef\xbf\xbe"), S("\xef\xbf\xbf"), S("\xf0\x90\x80\x80"),
    S("\xf0\x90\x8f\xbf"), S("\xf0\x9d\x84\x9e"), S("\xf0\x9f\x98\x80"), S("\xf0\x9f\x98\x80\xf0\x9f\x98\x80"),
    S("\xf4\x8f\xb0\x80"), S("\xf4\x8f\xbf\xbf"), S("\xff"), S("]"), S("^"), S("^#"), S("^#c\n1"), S("^'"), S("^'1'"),
    S("^'a'"), S("^+1"), S("^,"), S("^.5"), S("^// c\n1"), S("^1"), S("^:"), S("^@"), S("^E5"), S("^FALSE"),
    S("^False"), S("^Inf"), S("^Infinity"), S("^NULL"), S("^NaN"), S("^None"), S("^Null"), S("^TRUE"), S("^True"),
    S("^\f"), S("^\v"), S("^\x1c"), S("^\x1f"), S("^\x85"), S("^\xc2\xa0"), S("^\xe2\x80\x83"), S("^\xef\xbb\xbf"),
    S("^\xef\xbb\xbf[]"), S("^\xff"), S("^]"), S("^e5"), S("^inf"), S("^undefined"), S("^yes"), S("^}"), S("a"),
    S("a "), S("aB"), S("a\0"), S("a\0b"), S("a\0c"), S("a\\nb"), S("a\nb"), S("a\tb"), S("a\xc3\xa9"),
    S("a\xc3\xa9\xf0\x9f\x98\x80\n"), S("a\xf0\x9f\x98\x80"), S("aa"), S("aaa"), S("aab"), S("ab"),
    S("ab\xe2\x82\xac"), S("aba"), S("abb"), S("abc"), S("abcd"), S("abcdef"), S("abcdefghijklmnop"),
    S("abcdefghijklmnopqrstuvwxyz"), S("abcdefghijklmnopqrstuvwxyz0123456789"), S("arena"),
    S("arena_exact_content_containers"), S("arena_exact_content_numbers"), S("arena_exact_content_strings"),
    S("arena_use_grows_with_document"), S("arg_errors"), S("array_at_element_cap"), S("array_elements"),
    S("array_over_element_cap"), S("array_structure_errors"), S("b"), S("b\""), S("b\xf0\x9f\x98\x80"), S("ba"),
    S("baa"), S("bab"), S("bad_escape_letters"), S("bad_unicode_escape_digits"), S("bb"), S("bba"), S("bbb"), S("c"),
    S("c\""), S("collide_distinct"), S("collide_repeat_last"), S("comments_and_extensions_rejected"), S("corpus"),
    S("d"), S("depth_arrays_boundaries"), S("depth_checked_before_the_rest_is_read"), S("depth_default_is_64"),
    S("depth_is_open_containers_not_total"), S("depth_mixed_containers"), S("depth_objects_boundaries"),
    S("depth_zero_allows_scalars_only"), S("dom_independent_of_input"), S("duplicate_key_in_a_large_object"),
    S("duplicate_keys"), S("e"), S("e+"), S("e5"), S("element_limit_counts_every_value"),
    S("element_limit_scalars_and_containers"), S("element_limit_with_generated_arrays"), S("empty_and_blank_input"),
    S("empty_containers"), S("error_codes_distinct"), S("escape_key"), S("escape_over_limit"), S("escape_string"),
    S("escapes_in_keys"), S("every_continuation_or_invalid_lead_byte"), S("every_leading_byte"),
    S("every_printable_ascii_raw"), S("every_trailing_byte"), S("exponent_needs_a_digit"),
    S("exponent_sign_after_input_end"), S("f"), S("f^"), S("fa"), S("fa^"), S("fal"), S("fal^"), S("fal^x"),
    S("fals"), S("fals^"), S("fals^x"), S("fals^y"), S("false"), S("false ^x"), S("false x"), S("false]"),
    S("false^]"), S("false^e"), S("falsee"), S("falsx"), S("falsy"), S("falx"), S("first"),
    S("fraction_needs_a_digit"), S("gG/:@`xz -+.\"\\"), S("hell\xc3\xa9"), S("hello world"), S("hex_digit_positions"),
    S("hi"), S("high_surrogate_then_bad_escape"), S("high_surrogate_then_low_escape"),
};

static void t_corpus_b(ctest_t *t) {
    size_t i;
    for (i = 0; i < NELEM(CORPUS); i++) {
        diff_one(t, CORPUS[i], NULL, NULL);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

CTEST_SUITE("diff_corpus_b", {"corpus_b", t_corpus_b})
