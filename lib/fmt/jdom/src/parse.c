#include <string.h>

#include "lib/fmt/jdom/src/internal.h"
#include "lib/fmt/jkidx/jkidx.h"
#include "lib/fmt/jnum/jnum.h"
#include "lib/fmt/jstr/jstr.h"
#include "lib/fmt/jtok/jtok.h"

typedef struct json_member member_t;

static const char g_empty[1] = {0};

json_limits_t json_limits_default(void) {
    json_limits_t l = {JSON_MAX_DEPTH, JSON_MAX_INPUT, (size_t)1 << 20, 1048576};
    return l;
}

static json_err_t fail(json_parser_t *p, json_err_t e, size_t off) {
    p->err = off;
    return e;
}

static json_err_t nomem(json_parser_t *p) { return fail(p, JSON_E_NOMEM, p->i); }

static void skip_ws(json_parser_t *p) { p->i = jtok_skip_ws(p->s, p->n, p->i); }

/* The jstr error codes in order, as json_err_t. */
static const json_err_t g_str_err[] = {JSON_OK, JSON_E_SYNTAX, JSON_E_UTF8, JSON_E_LIMIT};

/* p->i at the opening quote. On success p->i is past the closing quote and *out_len is the decoded length; with
 * dst != NULL the decoded bytes are written. On failure p->err is the error offset. */
static json_err_t decode_str(json_parser_t *p, char *dst, size_t *out_len) {
    jstr_span_t in = {p->s, p->n};
    jstr_result_t res = {.end = p->i, .err = p->err};
    jstr_err_t e = jstr_decode(in, p->i, p->lim.max_string, dst, &res);
    p->i = res.end;
    p->err = res.err;
    *out_len = res.out_len;
    return g_str_err[e];
}

/* Decodes the string at p->i into the arena: a counting pass first, so errors win over NOMEM and the
 * allocation is exact. */
static json_err_t read_str(json_parser_t *p, core_str_t *out) {
    size_t start = p->i, len, len2;
    char *buf = NULL;
    json_err_t e = decode_str(p, NULL, &len);
    if (e != JSON_OK) {
        return e;
    }
    if (len == 0) {
        out->ptr = g_empty;
        out->len = 0;
        return JSON_OK;
    }
    buf = core_arena_alloc(p->a, len, 1);
    if (buf == NULL) {
        return nomem(p);
    }
    /* The second pass re-reads what the first accepted: same bytes, same limits, so it cannot fail and ends
     * where the first did. */
    p->i = start;
    (void)decode_str(p, buf, &len2);
    out->ptr = buf;
    out->len = len;
    return JSON_OK;
}

/* Matches the rest of a literal: its first letter, at p->i, already selected it in start_type. */
static json_err_t literal(json_parser_t *p, const char *rest, size_t len) {
    jtok_rest_t r = {rest, len};
    jtok_lit_result_t res = {p->i, p->err};
    bool ok = jtok_literal(p->s, p->n, p->i + 1, r, &res);
    p->i = res.end;
    p->err = res.err;
    return ok ? JSON_OK : JSON_E_SYNTAX;
}

static json_err_t read_number(json_parser_t *p, core_str_t *out) {
    size_t start = p->i;
    char *buf;
    if (!jnum_scan(p->s, p->n, start, &p->i, &p->err)) {
        return JSON_E_NUMBER;
    }
    buf = core_arena_alloc(p->a, p->i - start, 1);
    if (buf == NULL) {
        return nomem(p);
    }
    memcpy(buf, p->s + start, p->i - start);
    out->ptr = buf;
    out->len = p->i - start;
    return JSON_OK;
}

static json_err_t scalar(json_parser_t *p, json_value_t *v) {
    switch (v->type) {
    case JSON_STRING: return read_str(p, &v->u.s);
    case JSON_NUMBER: return read_number(p, &v->u.s);
    case JSON_NULL: return literal(p, "ull", 3);
    default:
        v->b = p->s[p->i] == 't';
        return v->b ? literal(p, "rue", 3) : literal(p, "alse", 4);
    }
}

/* jtok kinds in order, as DOM types. */
static const json_type_t g_kind_type[] = {JSON_NONE, JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT};

static json_type_t start_type(unsigned char c) { return g_kind_type[jtok_kind(c)]; }

/* Links v as the next child of the current container p->cur (never NULL here). */
static void link_node(json_parser_t *p, json_value_t *v) {
    v->parent = p->cur;
    if (p->cur->u.c.first == NULL) {
        p->cur->u.c.first = v;
        p->cur->u.c.last = v;
        p->cur->u.c.n = 1;
    } else {
        p->cur->u.c.last->next = v;
        p->cur->u.c.last = v;
        p->cur->u.c.n++;
    }
}

/* Allocates a zeroed node of type ty, unlinked. NULL: out of memory. */
static json_value_t *alloc_node(json_parser_t *p, json_type_t ty) {
    json_value_t *v = core_arena_alloc(p->a, sizeof *v, _Alignof(json_value_t));
    if (v == NULL) {
        return NULL;
    }
    memset(v, 0, sizeof *v);
    v->type = ty;
    return v;
}

/* Checks that a value may start at the cursor and yields its type. */
static json_err_t value_check(json_parser_t *p, json_type_t *out) {
    json_type_t ty;
    skip_ws(p);
    if (p->i >= p->n) {
        return fail(p, JSON_E_SYNTAX, p->n);
    }
    ty = start_type(p->s[p->i]);
    if (ty == JSON_NONE) {
        return fail(p, JSON_E_SYNTAX, p->i);
    }
    if ((ty == JSON_ARRAY || ty == JSON_OBJECT) && p->depth >= p->lim.max_depth) {
        return fail(p, JSON_E_DEPTH, p->i);
    }
    if (p->elems >= p->lim.max_elements) {
        return fail(p, JSON_E_LIMIT, p->i);
    }
    *out = ty;
    return JSON_OK;
}

/* Reads the scalar, or opens the container, for the linked node v. */
static json_err_t value_finish(json_parser_t *p, json_value_t *v, json_type_t ty) {
    bool box = ty == JSON_ARRAY || ty == JSON_OBJECT;
    v->type = ty;
    p->elems++;
    p->just_opened = box;
    if (!box) {
        return scalar(p, v);
    }
    p->cur = v;
    p->depth++;
    p->i++;
    return JSON_OK;
}

/* Starts the document's root value: the only node without a container. */
static json_err_t root_start(json_parser_t *p) {
    json_type_t ty;
    json_value_t *v;
    json_err_t e = value_check(p, &ty);
    if (e != JSON_OK) {
        return e;
    }
    v = alloc_node(p, ty);
    if (v == NULL) {
        return nomem(p);
    }
    p->root = v;
    return value_finish(p, v, ty);
}

/* `pre` is the already linked member node of an object, or NULL (an array element). */
static json_err_t value_start(json_parser_t *p, json_value_t *pre) {
    json_type_t ty;
    json_value_t *v = pre;
    json_err_t e = value_check(p, &ty);
    if (e != JSON_OK) {
        return e;
    }
    if (v == NULL) {
        v = alloc_node(p, ty);
        if (v == NULL) {
            return nomem(p);
        }
        link_node(p, v);
    }
    return value_finish(p, v, ty);
}

/* Allocates the member node for `key` under the current object and links it. NULL: out of memory. */
static member_t *new_member(json_parser_t *p, core_str_t key) {
    member_t *m = core_arena_alloc(p->a, sizeof *m, _Alignof(member_t));
    if (m == NULL) {
        return NULL;
    }
    memset(m, 0, sizeof *m);
    m->v.key = key;
    m->idx.key = key;
    link_node(p, &m->v);
    return m;
}

static json_err_t member(json_parser_t *p) {
    core_str_t key;
    size_t start;
    json_err_t e;
    member_t *m;
    skip_ws(p);
    if (!jtok_byte_is(p->s, p->n, p->i, '"')) {
        return fail(p, JSON_E_SYNTAX, p->i);
    }
    start = p->i;
    e = read_str(p, &key);
    if (e != JSON_OK) {
        return e;
    }
    m = new_member(p, key);
    if (m == NULL) {
        return nomem(p);
    }
    if (!jkidx_insert(&p->cur->u.c.tree, &m->idx)) {
        return fail(p, JSON_E_SYNTAX, start);
    }
    skip_ws(p);
    if (!jtok_byte_is(p->s, p->n, p->i, ':')) {
        return fail(p, JSON_E_SYNTAX, p->i);
    }
    p->i++;
    return value_start(p, &m->v);
}

static json_err_t close_container(json_parser_t *p) {
    json_value_t *c = p->cur;
    json_value_t *const *items = NULL;
    json_value_t **w;
    json_value_t *ch;
    if (c->u.c.n > 0) {
        w = core_arena_alloc(p->a, c->u.c.n * sizeof *w, _Alignof(json_value_t *));
        if (w == NULL) {
            return nomem(p);
        }
        items = w;
        for (ch = c->u.c.first; ch != NULL; ch = ch->next) {
            *w++ = ch;
        }
    }
    c->u.c.items = items;
    p->cur = c->parent;
    p->depth--;
    p->i++;
    p->just_opened = false;
    return JSON_OK;
}

static json_err_t next_step(json_parser_t *p) {
    unsigned char closer = p->cur->type == JSON_ARRAY ? ']' : '}';
    bool first = p->just_opened;
    skip_ws(p);
    if (p->i >= p->n) {
        return fail(p, JSON_E_SYNTAX, p->n);
    }
    p->just_opened = false;
    if (p->s[p->i] == closer) {
        return close_container(p);
    }
    if (!first) {
        if (p->s[p->i] != ',') {
            return fail(p, JSON_E_SYNTAX, p->i);
        }
        p->i++;
    }
    return p->cur->type == JSON_ARRAY ? value_start(p, NULL) : member(p);
}

static json_err_t run(core_arena_t *a, core_str_t in, const json_limits_t *lim, const json_value_t **root,
                      size_t *off) {
    json_parser_t p;
    json_err_t e;
    memset(&p, 0, sizeof p);
    p.s = (const unsigned char *)in.ptr;
    p.n = in.len;
    p.a = a;
    p.lim = *lim;
    e = root_start(&p);
    while (e == JSON_OK && p.cur != NULL) {
        e = next_step(&p);
    }
    if (e == JSON_OK) {
        skip_ws(&p);
        e = p.i < p.n ? fail(&p, JSON_E_SYNTAX, p.i) : JSON_OK;
    }
    *off = e == JSON_OK ? 0 : p.err;
    *root = e == JSON_OK ? p.root : NULL;
    return e;
}

json_err_t json_parse(core_arena_t *a, core_str_t in, const json_limits_t *lim, const json_value_t **root,
                      size_t *err_offset) {
    json_limits_t l = lim != NULL ? *lim : json_limits_default();
    size_t off = 0, mark;
    json_err_t e;
    if (root == NULL) {
        if (err_offset != NULL) {
            *err_offset = 0;
        }
        return JSON_E_ARG;
    }
    *root = NULL;
    if (a == NULL || (in.ptr == NULL && in.len > 0)) {
        e = JSON_E_ARG;
    } else if (l.max_depth > JSON_MAX_DEPTH || l.max_input > JSON_MAX_INPUT) {
        e = JSON_E_LIMIT;
    } else if (in.len > l.max_input) {
        e = JSON_E_LIMIT;
        off = l.max_input;
    } else {
        mark = core_arena_mark(a);
        e = run(a, in, &l, root, &off);
        if (e != JSON_OK) {
            /* mark came from this arena a moment ago and the arena only grew since, so the rewind is valid. */
            (void)core_arena_reset_to(a, mark);
        }
    }
    if (err_offset != NULL) {
        *err_offset = off;
    }
    return e;
}
