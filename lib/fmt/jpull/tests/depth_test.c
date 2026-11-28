/* Tests for jpull.h: the depth cap JPULL_DEPTH_CAP (128) above the default JPULL_MAX_DEPTH (64): jpull_init at the
 * cap, documents of depth 128 and 129, the object/array bit of every level across the 64/65 word boundary, schema
 * bits at deep levels, and chunk independence at depth 128. Public header only. */
#include <stdint.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jpull/jpull.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))

typedef struct {
    jpull_kind_t kind;   /* the last kind: JP_END or JP_ERROR */
    jpull_err_t err;
    uint64_t offset;
    uint64_t sig;        /* hash of every token's kind, offset and text length */
} out_t;

static unsigned char g_scratch[64];
static char g_doc[2048];

static void mix(uint64_t *h, uint64_t v) { *h = (*h ^ v) * 1099511628211ull; }

/* Runs g_doc[0..n) in chunks of `cs` bytes (0 = whole). `sch` (may be NULL) is declared on the sch_at-th object
 * (1 = the first JP_BEGIN_OBJ) as soon as its JP_BEGIN_OBJ is returned. */
static out_t run(size_t n, size_t cs, const jpull_limits_t *lim, const jpull_schema_t *sch, size_t sch_at) {
    jpull_t p;
    jpull_tok_t tok = {0};
    out_t o = {JP_ERROR, JPULL_OK, 0, 14695981039346656037ull};
    size_t fed = 0, nobj = 0, guard;
    if (!jpull_init(&p, g_scratch, sizeof g_scratch, lim)) {
        o.err = JPULL_E_ARG;
        return o;
    }
    for (guard = 0; guard < 100000u; guard++) {
        jpull_kind_t k = jpull_next(&p, &tok);
        if (k == JP_NEED_MORE) {
            size_t len = cs == 0 || n - fed < cs ? n - fed : cs;
            if (!jpull_feed(&p, (core_str_t){g_doc + fed, len}, fed + len == n)) break;
            fed += len;
            continue;
        }
        mix(&o.sig, (uint64_t)k);
        mix(&o.sig, tok.offset);
        mix(&o.sig, tok.text.len);
        if (k == JP_BEGIN_OBJ && sch != NULL && ++nobj == sch_at && !jpull_schema(&p, sch)) break;
        if (k == JP_END || k == JP_ERROR) {
            o.kind = k;
            o.err = tok.err;
            o.offset = tok.offset;
            return o;
        }
    }
    o.err = JPULL_E_ARG;
    return o;
}

/* Alternating nesting of `d` levels, level 1 outermost; odd levels are arrays when first_arr, else objects.
 * The closer of level `bad` (0 = none) is of the wrong kind; *bad_off is its offset. */
static size_t alt_doc(size_t d, bool first_arr, size_t bad, size_t *bad_off) {
    size_t lvl, n = 0;
    for (lvl = 1; lvl <= d; lvl++) {
        if ((lvl % 2 == 1) == first_arr) {
            g_doc[n++] = '[';
        } else {
            memcpy(g_doc + n, "{\"k\":", 5);
            n += 5;
        }
    }
    g_doc[n++] = '1';
    for (lvl = d; lvl >= 1; lvl--) {
        char right = (lvl % 2 == 1) == first_arr ? ']' : '}';
        if (lvl == bad) {
            *bad_off = n;
            right = right == ']' ? '}' : ']';
        }
        g_doc[n++] = right;
    }
    return n;
}

static size_t nest_arrays(size_t d) {
    size_t i;
    for (i = 0; i < d; i++) {
        g_doc[i] = '[';
        g_doc[d + i] = ']';
    }
    return 2 * d;
}

static size_t nest_objects(size_t d) {
    size_t i, n = 0;
    for (i = 0; i < d; i++) {
        memcpy(g_doc + n, "{\"a\":", 5);
        n += 5;
    }
    g_doc[n++] = '1';
    for (i = 0; i < d; i++) {
        g_doc[n++] = '}';
    }
    return n;
}

static void t_cap_constants_and_state_size(ctest_t *t) {
    jpull_limits_t d = jpull_limits_default();
    CHECK_EQ_U64(t, JPULL_DEPTH_CAP, 128);
    CHECK_EQ_U64(t, JPULL_MAX_DEPTH, 64);
    CHECK_EQ_U64(t, d.max_depth, 64);
    CHECK_EQ_U64(t, sizeof(jpull_t), 240);
}

static void t_init_accepts_the_cap_and_refuses_one_more(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tok;
    jpull_limits_t at = {JPULL_DEPTH_CAP, SIZE_MAX, false}, over = {JPULL_DEPTH_CAP + 1, SIZE_MAX, false};
    jpull_limits_t mid = {JPULL_MAX_DEPTH + 1, SIZE_MAX, false}, big = {SIZE_MAX, SIZE_MAX, false};
    CHECK(t, jpull_init(&p, g_scratch, 8, &at));
    CHECK(t, jpull_init(&p, g_scratch, 8, &mid));
    CHECK(t, !jpull_init(&p, g_scratch, 8, &over));
    CHECK_EQ_I64(t, jpull_next(&p, &tok), JP_ERROR);
    CHECK_EQ_I64(t, tok.err, JPULL_E_ARG);
    CHECK_EQ_U64(t, tok.offset, 0);
    CHECK(t, !jpull_init(&p, g_scratch, 8, &big));
}

static void t_depth_128_accepted_129_refused(ctest_t *t) {
    static const size_t cs[] = {0, 1, 3};
    jpull_limits_t lim = {128, SIZE_MAX, false};
    size_t i, n;
    for (i = 0; i < NELEM(cs); i++) {
        out_t o;
        n = nest_arrays(128);
        o = run(n, cs[i], &lim, NULL, 0);
        CHECK_EQ_I64(t, o.kind, JP_END);
        CHECK_EQ_U64(t, o.offset, n);
        n = nest_objects(128);
        o = run(n, cs[i], &lim, NULL, 0);
        CHECK_EQ_I64(t, o.kind, JP_END);
        CHECK_EQ_U64(t, o.offset, n);
        o = run(nest_arrays(129), cs[i], &lim, NULL, 0);
        CHECK_EQ_I64(t, o.err, JPULL_E_DEPTH);
        CHECK_EQ_U64(t, o.offset, 128);
        o = run(nest_objects(129), cs[i], &lim, NULL, 0);
        CHECK_EQ_I64(t, o.err, JPULL_E_DEPTH);
        CHECK_EQ_U64(t, o.offset, 128 * 5);
    }
}

static void t_default_still_refuses_65(ctest_t *t) {
    out_t o = run(nest_arrays(65), 0, NULL, NULL, 0);
    CHECK_EQ_I64(t, o.err, JPULL_E_DEPTH);
    CHECK_EQ_U64(t, o.offset, 64);
    o = run(nest_arrays(64), 0, NULL, NULL, 0);
    CHECK_EQ_I64(t, o.kind, JP_END);
}

static void t_container_kind_at_every_level_across_the_word_boundary(ctest_t *t) {
    static const size_t bads[] = {1, 2, 32, 33, 62, 63, 64, 65, 66, 67, 96, 126, 127, 128};
    jpull_limits_t lim = {128, SIZE_MAX, false};
    size_t i, off = 0, pol;
    for (pol = 0; pol < 2; pol++) {
        size_t n = alt_doc(128, pol == 0, 0, &off);
        out_t o = run(n, 0, &lim, NULL, 0);
        CHECK_EQ_I64(t, o.kind, JP_END);
        for (i = 0; i < NELEM(bads); i++) {
            n = alt_doc(128, pol == 0, bads[i], &off);
            o = run(n, 0, &lim, NULL, 0);
            CHECK_EQ_I64(t, o.err, JPULL_E_SYNTAX);
            CHECK_EQ_U64(t, o.offset, off);
        }
    }
}

static void t_depth_128_is_chunk_independent(ctest_t *t) {
    static const size_t cs[] = {1, 2, 3, 5, 7, 64, 100, 129};
    jpull_limits_t lim = {128, SIZE_MAX, false};
    size_t i, off = 0, n, variant;
    for (variant = 0; variant < 3; variant++) {
        out_t ref, o;
        n = alt_doc(128, true, variant == 1 ? 65 : 0, &off);
        if (variant == 2) {
            n = nest_arrays(129);
        }
        ref = run(n, 0, &lim, NULL, 0);
        CHECK_EQ_I64(t, ref.kind, variant == 0 ? JP_END : JP_ERROR);
        for (i = 0; i < NELEM(cs); i++) {
            o = run(n, cs[i], &lim, NULL, 0);
            CHECK_EQ_U64(t, o.sig, ref.sig);
            CHECK_EQ_I64(t, o.err, ref.err);
            CHECK_EQ_U64(t, o.offset, ref.offset);
        }
    }
}

/* ---- schema bits at deep levels ---- */

/* `arrays` nested arrays around the text `mid`. */
static size_t deep_obj(size_t arrays, const char *mid) {
    size_t n = 0, i, ml = strlen(mid);
    for (i = 0; i < arrays; i++) {
        g_doc[n++] = '[';
    }
    memcpy(g_doc + n, mid, ml);
    n += ml;
    for (i = 0; i < arrays; i++) {
        g_doc[n++] = ']';
    }
    return n;
}

static void t_schema_bits_at_levels_above_64(ctest_t *t) {
    static const core_str_t keys[] = {{"a", 1}};
    const jpull_schema_t sch = {keys, 1};
    jpull_limits_t lim = {128, SIZE_MAX, false};
    size_t n;
    n = deep_obj(70, "{\"a\":1}");
    CHECK_EQ_I64(t, run(n, 0, &lim, &sch, 1).kind, JP_END);
    n = deep_obj(70, "{\"b\":1}");
    CHECK_EQ_I64(t, run(n, 0, &lim, &sch, 1).err, JPULL_E_KEY);
    CHECK_EQ_U64(t, run(n, 0, &lim, &sch, 1).offset, 71);
    n = deep_obj(70, "{\"a\":1,\"a\":2}");
    CHECK_EQ_I64(t, run(n, 0, &lim, &sch, 1).err, JPULL_E_SYNTAX);
    n = deep_obj(70, "{\"b\":1}");
    CHECK_EQ_I64(t, run(n, 0, &lim, NULL, 0).kind, JP_END);
}

static void t_schema_bit_of_a_low_level_does_not_alias_a_high_one(ctest_t *t) {
    static const core_str_t keys[] = {{"k", 1}};
    const jpull_schema_t sch = {keys, 1};
    jpull_limits_t lim = {128, SIZE_MAX, false};
    size_t n = 0, i;
    out_t o;
    /* level 1: object with a schema; level 66: an object without one, 65 levels deeper. */
    g_doc[n++] = '{';
    memcpy(g_doc + n, "\"k\":", 4);
    n += 4;
    for (i = 0; i < 64; i++) {
        g_doc[n++] = '[';
    }
    memcpy(g_doc + n, "{\"zzz\":1}", 9);
    n += 9;
    for (i = 0; i < 64; i++) {
        g_doc[n++] = ']';
    }
    g_doc[n++] = '}';
    o = run(n, 0, &lim, &sch, 1);
    CHECK_EQ_I64(t, o.kind, JP_END);
    /* the level 1 schema is still in force after the deep levels closed */
    memcpy(g_doc + n - 1, ",\"k\":2}", 7);
    o = run(n + 6, 0, &lim, &sch, 1);
    CHECK_EQ_I64(t, o.err, JPULL_E_SYNTAX);
    memcpy(g_doc + n - 1, ",\"q\":2}", 7);
    o = run(n + 6, 0, &lim, &sch, 1);
    CHECK_EQ_I64(t, o.err, JPULL_E_KEY);
}

CTEST_SUITE("depth",
    {"cap_constants_and_state_size", t_cap_constants_and_state_size},
    {"init_accepts_the_cap_and_refuses_one_more", t_init_accepts_the_cap_and_refuses_one_more},
    {"depth_128_accepted_129_refused", t_depth_128_accepted_129_refused},
    {"default_still_refuses_65", t_default_still_refuses_65},
    {"container_kind_at_every_level_across_the_word_boundary", t_container_kind_at_every_level_across_the_word_boundary},
    {"depth_128_is_chunk_independent", t_depth_128_is_chunk_independent},
    {"schema_bits_at_levels_above_64", t_schema_bits_at_levels_above_64},
    {"schema_bit_of_a_low_level_does_not_alias_a_high_one", t_schema_bit_of_a_low_level_does_not_alias_a_high_one})
