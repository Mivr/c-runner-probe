/* lib/fmt/jpull/src/jpull.c: streaming (pull) RFC 8259 parser: nesting, depth limit, key/value order and schemas over
 * the byte-level scanner lib/fmt/jlex (strings, numbers, literals). The decisions and error offsets are jdom's (see
 * jpull.h). The whole state lives in the caller's jpull_t. */
#include "lib/fmt/jpull/jpull.h"

#include "lib/base/core/str.h"
#include "lib/fmt/jlex/jlex.h"
#include "lib/fmt/jpnum/jpnum.h"

typedef enum {
    ST_VALUE, ST_ARR_FIRST, ST_OBJ_FIRST, ST_KEY, ST_COLON, ST_AFTER, ST_DONE, /* structure; the scanner is idle */
    ST_END, ST_ERR
} st_t;

enum { GO = JP_NEED_MORE }; /* internal result of a byte step: consumed, no token yet */

typedef struct {
    jlex_t lx;                     /* the open string or literal, if any (skip_overlong: strings decode into win) */
    uint64_t tok_off, base;        /* token offset, bytes fed before this chunk */
    const unsigned char *cptr;
    unsigned char *scr;            /* skip_overlong only: the caller's scratch, cap bytes, and the max_string limit */
    size_t cap, lim, total;        /* total: bytes of the open (or last) string, key or number seen so far */
    size_t clen, pos;
    uint64_t obj_bits[2]; /* bit depth-1 (word (depth-1)/64): that container is an object */
    const core_str_t *skeys[JPULL_SCHEMA_NEST]; /* declared schemas, innermost last: keys, how many, which were seen */
    uint32_t sseen[JPULL_SCHEMA_NEST];
    unsigned char win[4];          /* skip_overlong only: one decoded character at a time */
    uint8_t snk[JPULL_SCHEMA_NEST], slvl[JPULL_SCHEMA_NEST]; /* schema i: its key count, its object's depth */
    uint8_t max_depth, depth, nsch, nst; /* nst: the open number's jpnum_t (skip_overlong only) */
    uint8_t st, err;                     /* st_t, jpull_err_t */
    bool hungry, last, can_schema, is_key, skip, innum;
} jp_t;

_Static_assert(sizeof(jp_t) <= sizeof(jpull_t), "jpull_t too small");
_Static_assert(_Alignof(jp_t) <= _Alignof(jpull_t), "jpull_t alignment");
_Static_assert((int)JLEX_E_SYNTAX == (int)JPULL_E_SYNTAX && (int)JLEX_E_LIMIT == (int)JPULL_E_LIMIT &&
                   (int)JLEX_E_NOMEM == (int)JPULL_E_NOMEM && (int)JLEX_E_UTF8 == (int)JPULL_E_UTF8 &&
                   (int)JLEX_E_NUMBER == (int)JPULL_E_NUMBER,
               "jlex_err_t must equal jpull_err_t");

jpull_limits_t jpull_limits_default(void) { return (jpull_limits_t){JPULL_MAX_DEPTH, SIZE_MAX, false}; }

/* ---- small helpers ---- */

static jpull_kind_t fail(jp_t *s, jpull_err_t e, uint64_t off) {
    s->st = ST_ERR;
    s->err = (uint8_t)e;
    s->tok_off = off;
    return JP_ERROR;
}

static uint64_t total(const jp_t *s) { return s->base + s->clen; }
static bool is_ws(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static bool is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

/* Bit of container level `lvl` (0 = outermost) in a two-word set. */
static bool bit_get(const uint64_t *w, size_t lvl) { return ((w[lvl / 64u] >> (lvl % 64u)) & 1u) != 0; }
static void bit_set(uint64_t *w, size_t lvl) { w[lvl / 64u] |= (uint64_t)1 << (lvl % 64u); }
static void bit_clear(uint64_t *w, size_t lvl) { w[lvl / 64u] &= ~((uint64_t)1 << (lvl % 64u)); }

/* The innermost open container has a declared schema (schemas nest like the containers they belong to). */
static bool top_has_schema(const jp_t *s) { return s->nsch > 0 && s->slvl[s->nsch - 1] == s->depth; }

static bool top_is_obj(const jp_t *s) { return bit_get(s->obj_bits, s->depth - 1); }

static void value_done(jp_t *s) { s->st = s->depth == 0 ? ST_DONE : ST_AFTER; }

/* ---- containers ---- */

static jpull_kind_t close_cont(jp_t *s, uint64_t o) {
    bool obj = top_is_obj(s);
    size_t lvl = s->depth - 1;
    if (top_has_schema(s)) {
        s->nsch--;
    }
    bit_clear(s->obj_bits, lvl);
    s->depth--;
    value_done(s);
    s->tok_off = o;
    return obj ? JP_END_OBJ : JP_END_ARR;
}

static jpull_kind_t open_cont(jp_t *s, unsigned char c, uint64_t o) {
    bool obj = c == '{';
    if (s->depth >= s->max_depth) return fail(s, JPULL_E_DEPTH, o);
    if (obj) {
        bit_set(s->obj_bits, s->depth);
    }
    s->depth++;
    s->st = obj ? ST_OBJ_FIRST : ST_ARR_FIRST;
    s->tok_off = o;
    return obj ? JP_BEGIN_OBJ : JP_BEGIN_ARR;
}

/* ---- scanner results ---- */

/* The text of the string, key or number just completed: in the scratch, or empty for an overlong one. */
static bool is_overlong(const jp_t *s) { return s->skip && s->total > s->cap; }

static core_str_t tok_text(const jp_t *s) {
    if (!s->skip) return jlex_text(&s->lx);
    return is_overlong(s) ? (core_str_t){NULL, 0} : (core_str_t){(const char *)s->scr, s->total};
}

/* The key just decoded, against the schema of its object. An overlong key matches no declared key. */
static jpull_kind_t schema_check(jp_t *s) {
    core_str_t k = tok_text(s);
    size_t j = (size_t)s->nsch - 1;
    uint32_t i = 0;
    if (!top_has_schema(s)) return GO;
    if (is_overlong(s)) return fail(s, JPULL_E_KEY, s->tok_off);
    while (i < s->snk[j] && !core_str_eq(s->skeys[j][i], k)) {
        i++;
    }
    if (i == s->snk[j]) return fail(s, JPULL_E_KEY, s->tok_off);
    if ((s->sseen[j] & ((uint32_t)1 << i)) != 0) return fail(s, JPULL_E_SYNTAX, s->tok_off);
    s->sseen[j] |= (uint32_t)1 << i;
    return GO;
}

static jpull_kind_t end_str(jp_t *s) {
    jpull_kind_t bad;
    if (!s->is_key) {
        value_done(s);
        return JP_STRING;
    }
    bad = schema_check(s);
    if (bad != GO) return bad;
    s->st = ST_COLON;
    return JP_KEY;
}

/* Maps a result of the scanner to a token. A number is complete without the byte that ended it (not consumed). */
static jpull_kind_t lexed(jp_t *s, jlex_res_t r) {
    s->tok_off = jlex_off(&s->lx);
    switch (r) {
    case JLEX_MORE: return GO;
    case JLEX_ERR: return fail(s, (jpull_err_t)jlex_err(&s->lx), s->tok_off);
    case JLEX_STR: return end_str(s);
    case JLEX_NUM:
        value_done(s);
        return JP_NUMBER;
    default: break;
    }
    value_done(s);
    return r == JLEX_TRUE ? JP_TRUE : r == JLEX_FALSE ? JP_FALSE : JP_NULL;
}

/* skip_overlong: the character the scanner just completed (it holds one at most) joins the string. It is kept while
 * the string fits the scratch; the length alone goes on counting after that. */
static jpull_kind_t absorb(jp_t *s) {
    size_t i, n = jlex_text(&s->lx).len;
    if (n == 0) return GO; /* a literal is open, not a string */
    if (n > s->lim - s->total) return fail(s, JPULL_E_LIMIT, jlex_off(&s->lx));
    if (!is_overlong(s) && n <= s->cap - s->total) {
        for (i = 0; i < n; i++) {
            s->scr[s->total + i] = s->win[i];
        }
    }
    s->total += n;
    jlex_str(&s->lx, jlex_off(&s->lx));
    return GO;
}

static jpull_kind_t lex_byte(jp_t *s, unsigned char c, uint64_t o) {
    jlex_res_t r = jlex_byte(&s->lx, c, o);
    jpull_kind_t k;
    if (r == JLEX_NUM) {
        s->pos--;
    }
    k = lexed(s, r);
    return k == GO && s->skip ? absorb(s) : k;
}

/* skip_overlong numbers: the grammar of jpnum, the bytes kept while they fit the scratch. */
static jpull_kind_t num_store(jp_t *s, unsigned char c) {
    if (s->total < s->cap) {
        s->scr[s->total] = c;
    }
    s->total++;
    return GO;
}

static jpull_kind_t num_done(jp_t *s) {
    s->innum = false;
    value_done(s);
    return JP_NUMBER;
}

static jpull_kind_t num_byte(jp_t *s, unsigned char c, uint64_t o) {
    jpnum_t n = jpnum_next((jpnum_t)s->nst, c);
    if (n == JPNUM_BAD) return fail(s, JPULL_E_NUMBER, o);
    if (n == JPNUM_END) {
        s->pos--;
        return num_done(s);
    }
    s->nst = (uint8_t)n;
    return num_store(s, c);
}

static jpull_kind_t num_begin(jp_t *s, unsigned char c, uint64_t o) {
    s->innum = true;
    s->nst = (uint8_t)jpnum_start(c);
    s->tok_off = o;
    s->total = 0;
    return num_store(s, c);
}

/* ---- structure ---- */

static jpull_kind_t begin_str(jp_t *s, bool is_key, uint64_t o) {
    s->is_key = is_key;
    if (s->skip) {
        jlex_init(&s->lx, s->win, sizeof s->win, SIZE_MAX);
        s->total = 0;
    }
    jlex_str(&s->lx, o);
    return GO;
}

static jpull_kind_t begin_value(jp_t *s, unsigned char c, uint64_t o) {
    if (c == '{' || c == '[') return open_cont(s, c, o);
    if (c == '"') return begin_str(s, false, o);
    if (c == 't' || c == 'f' || c == 'n') {
        jlex_lit(&s->lx, c, o);
        return GO;
    }
    if (c == '-' || is_digit(c)) return s->skip ? num_begin(s, c, o) : lexed(s, jlex_num(&s->lx, c, o));
    return fail(s, JPULL_E_SYNTAX, o);
}

static jpull_kind_t on_value(jp_t *s, unsigned char c, uint64_t o) {
    if (s->st == ST_ARR_FIRST && c == ']') return close_cont(s, o);
    return begin_value(s, c, o);
}

static jpull_kind_t on_key(jp_t *s, unsigned char c, uint64_t o) {
    if (s->st == ST_OBJ_FIRST && c == '}') return close_cont(s, o);
    return c == '"' ? begin_str(s, true, o) : fail(s, JPULL_E_SYNTAX, o);
}

static jpull_kind_t on_colon(jp_t *s, unsigned char c, uint64_t o) {
    s->st = ST_VALUE;
    return c == ':' ? GO : fail(s, JPULL_E_SYNTAX, o);
}

static jpull_kind_t on_after(jp_t *s, unsigned char c, uint64_t o) {
    bool obj = top_is_obj(s);
    if (c == (obj ? '}' : ']')) return close_cont(s, o);
    s->st = obj ? ST_KEY : ST_VALUE;
    return c == ',' ? GO : fail(s, JPULL_E_SYNTAX, o);
}

static jpull_kind_t on_done(jp_t *s, unsigned char c, uint64_t o) {
    (void)c;
    return fail(s, JPULL_E_SYNTAX, o);
}
typedef jpull_kind_t (*step_fn)(jp_t *, unsigned char, uint64_t);

static const step_fn k_step[] = {
    [ST_VALUE] = on_value, [ST_ARR_FIRST] = on_value, [ST_OBJ_FIRST] = on_key, [ST_KEY] = on_key,
    [ST_COLON] = on_colon, [ST_AFTER] = on_after,     [ST_DONE] = on_done,
};

/* The input ended (the last chunk is used up). */
static jpull_kind_t finish(jp_t *s) {
    if (s->innum) return jpnum_complete((jpnum_t)s->nst) ? num_done(s) : fail(s, JPULL_E_NUMBER, total(s));
    if (jlex_active(&s->lx)) return lexed(s, jlex_end(&s->lx, total(s)));
    if (s->st == ST_DONE) {
        s->st = ST_END;
        s->tok_off = total(s);
        return JP_END;
    }
    return fail(s, JPULL_E_SYNTAX, total(s));
}

static jpull_kind_t advance(jp_t *s) {
    jpull_kind_t k;
    unsigned char c;
    uint64_t o;
    if (s->st == ST_END || s->st == ST_ERR) return s->st == ST_END ? JP_END : JP_ERROR;
    for (;;) {
        if (s->pos >= s->clen) return s->last ? finish(s) : JP_NEED_MORE;
        c = s->cptr[s->pos];
        o = s->base + s->pos;
        s->pos++;
        if (s->innum) {
            k = num_byte(s, c, o);
        } else if (jlex_active(&s->lx)) {
            k = lex_byte(s, c, o);
        } else if (is_ws(c)) {
            continue;
        } else {
            k = k_step[s->st](s, c, o);
        }
        if (k != GO) return k;
    }
}

/* ---- public API ---- */

static void fill(const jp_t *s, jpull_kind_t k, jpull_tok_t *t) {
    if (t == NULL) {
        return;
    }
    t->kind = k;
    t->text = (core_str_t){NULL, 0};
    t->offset = k == JP_NEED_MORE ? total(s) : s->tok_off;
    t->err = k == JP_ERROR ? (jpull_err_t)s->err : JPULL_OK;
    t->overlong = false;
    if (k == JP_KEY || k == JP_STRING || k == JP_NUMBER) {
        t->text = tok_text(s);
        t->overlong = is_overlong(s);
    }
}


bool jpull_init(jpull_t *p, void *scratch, size_t scratch_cap, const jpull_limits_t *lim) {
    jpull_limits_t l = lim != NULL ? *lim : jpull_limits_default();
    bool ok = (scratch != NULL || scratch_cap == 0) && l.max_depth <= JPULL_DEPTH_CAP;
    jp_t *s = (jp_t *)p;
    if (p == NULL) return false;
    *s = (jp_t){.max_depth = (uint8_t)l.max_depth,
                .scr = scratch,
                .cap = scratch_cap,
                .lim = l.max_string,
                .skip = l.skip_overlong,
                .st = ok ? ST_VALUE : ST_ERR,
                .err = JPULL_E_ARG, /* read only in ST_ERR */
                .hungry = ok};
    jlex_init(&s->lx, scratch, scratch_cap, l.max_string);
    return ok;
}

bool jpull_feed(jpull_t *p, core_str_t chunk, bool last) {
    jp_t *s = (jp_t *)p;
    if (p == NULL || (chunk.ptr == NULL && chunk.len > 0) || !s->hungry) return false;
    s->base += s->clen;
    s->cptr = (const unsigned char *)chunk.ptr;
    s->clen = chunk.len;
    s->pos = 0;
    s->last = last;
    s->hungry = false;
    s->can_schema = false;
    return true;
}

jpull_kind_t jpull_next(jpull_t *p, jpull_tok_t *t) {
    jp_t *s = (jp_t *)p;
    jpull_kind_t k;
    if (p == NULL) {
        if (t != NULL) {
            *t = (jpull_tok_t){JP_ERROR, {NULL, 0}, 0, JPULL_E_ARG, false};
        }
        return JP_ERROR;
    }
    k = advance(s);
    s->hungry = k == JP_NEED_MORE;
    s->can_schema = k == JP_BEGIN_OBJ;
    fill(s, k, t);
    return k;
}

bool jpull_schema(jpull_t *p, const jpull_schema_t *sch) {
    jp_t *s = (jp_t *)p;
    size_t i;
    if (p == NULL || sch == NULL || (sch->keys == NULL && sch->nkeys > 0) || sch->nkeys > JPULL_SCHEMA_MAX_KEYS) {
        return false;
    }
    for (i = 0; s->skip && i < sch->nkeys; i++) {
        if (sch->keys[i].len > s->cap) return false;
    }
    if (!s->can_schema || s->nsch >= JPULL_SCHEMA_NEST) return false;
    s->skeys[s->nsch] = sch->keys;
    s->snk[s->nsch] = (uint8_t)sch->nkeys;
    s->sseen[s->nsch] = 0;
    s->slvl[s->nsch] = s->depth;
    s->nsch++;
    s->can_schema = false;
    return true;
}
