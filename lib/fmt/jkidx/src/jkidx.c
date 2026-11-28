#include "lib/fmt/jkidx/jkidx.h"

#include <string.h>

static int key_cmp(core_str_t a, core_str_t b) {
    if (a.len < b.len) {
        return -1;
    }
    if (a.len > b.len) {
        return 1;
    }
    return a.len == 0 ? 0 : memcmp(a.ptr, b.ptr, a.len);
}

static bool is_red(const jkidx_node_t *m) { return m != NULL && m->red; }

static jkidx_node_t *rot1(jkidx_node_t *r, int dir) {
    jkidx_node_t *s = r->kid[!dir];
    r->kid[!dir] = s->kid[dir];
    s->kid[dir] = r;
    r->red = true;
    s->red = false;
    return s;
}

static jkidx_node_t *rot2(jkidx_node_t *r, int dir) {
    r->kid[!dir] = rot1(r->kid[!dir], !dir);
    return rot1(r, dir);
}

/* Repairs a red-red pair (q under p) found while descending; g is p's parent, t g's parent. */
static void fix_red(jkidx_node_t *t, jkidx_node_t *g, jkidx_node_t *p, jkidx_node_t *q, int last) {
    int d2;
    if (is_red(q) && is_red(p)) {
        d2 = t->kid[1] == g;
        t->kid[d2] = q == p->kid[last] ? rot1(g, !last) : rot2(g, !last);
    }
}

/* Descends from head.kid[1] (possibly empty: head is the first parent), splitting 4-nodes on the way, and attaches `nn` as a red leaf.
 * false: an equal key is already present. */
static bool descend(jkidx_node_t *head, jkidx_node_t *nn) {
    jkidx_node_t *g = NULL, *t = NULL, *p = head, *q = head->kid[1];
    int dir = 1, last = dir, c;
    for (;;) {
        if (q == NULL) {
            q = nn;
            p->kid[dir] = nn;
        } else if (is_red(q->kid[0]) && is_red(q->kid[1])) {
            q->red = true;
            q->kid[0]->red = false;
            q->kid[1]->red = false;
        }
        fix_red(t, g, p, q, last);
        if (q == nn) {
            return true;
        }
        c = key_cmp(q->key, nn->key);
        last = dir;
        if (c < 0) {
            dir = 1;
        } else if (c > 0) {
            dir = 0;
        } else {
            return false;
        }
        t = g != NULL ? g : t;
        g = p;
        p = q;
        q = q->kid[dir];
    }
}

bool jkidx_insert(jkidx_node_t **root, jkidx_node_t *nn) {
    jkidx_node_t head = {.kid = {NULL, *root}};
    bool ok;
    nn->red = true;
    ok = descend(&head, nn);
    *root = head.kid[1];
    (*root)->red = false;
    return ok;
}
