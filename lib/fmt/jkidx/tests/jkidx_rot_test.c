/* Tests for jkidx/jkidx.h: the exact shape after the two smallest red-red repairs (a double rotation under the
 * root), in a binary of their own. Every other test of the suite builds trees that a faulty repair step corrupts
 * into a loop or a NULL dereference; here the first wrong shape is a failed check and the test returns at once.
 * Public header only. */
#include <stddef.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jkidx/jkidx.h"

static jkidx_node_t g_n[3];
static jkidx_node_t *g_root;

static void put(size_t i, const char *k) {
    memset(&g_n[i], 0, sizeof g_n[i]);
    g_n[i].key.ptr = k;
    g_n[i].key.len = 1;
}

/* After inserting `first`, `second`, `third` (single-character keys), the tree is the middle key as a black root
 * with the other two as red leaves, on its smaller and larger side. The checks stop at the first wrong link. */
static void shape(ctest_t *t, const char *first, const char *second, const char *third) {
    static const char lo = '1', mid = '2', hi = '3';
    jkidx_node_t *r;
    g_root = NULL;
    put(0, first);
    put(1, second);
    put(2, third);
    CHECK(t, jkidx_insert(&g_root, &g_n[0]));
    CHECK(t, jkidx_insert(&g_root, &g_n[1]));
    CHECK(t, jkidx_insert(&g_root, &g_n[2]));
    r = g_root;
    if (r == NULL || r->key.ptr[0] != mid || r->red || r->kid[0] == NULL || r->kid[1] == NULL) {
        CHECK(t, false);
        return;
    }
    CHECK(t, r->kid[0]->key.ptr[0] == lo);
    CHECK(t, r->kid[1]->key.ptr[0] == hi);
    CHECK(t, r->kid[0]->red);
    CHECK(t, r->kid[1]->red);
    CHECK(t, r->kid[0]->kid[0] == NULL && r->kid[0]->kid[1] == NULL);
    CHECK(t, r->kid[1]->kid[0] == NULL && r->kid[1]->kid[1] == NULL);
}

static void t_one_three_two(ctest_t *t) { shape(t, "1", "3", "2"); }
static void t_three_one_two(ctest_t *t) { shape(t, "3", "1", "2"); }
static void t_one_two_three(ctest_t *t) { shape(t, "1", "2", "3"); }
static void t_three_two_one(ctest_t *t) { shape(t, "3", "2", "1"); }

CTEST_SUITE("jkidx_rot",
    {"one_three_two", t_one_three_two},
    {"three_one_two", t_three_one_two},
    {"one_two_three", t_one_two_three},
    {"three_two_one", t_three_two_one})
