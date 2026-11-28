/* Tests for jpull.h: the chunk-lifetime contract. The caller feeds ONE small buffer: copy a piece in, jpull_feed,
 * drain jpull_next until JP_NEED_MORE, then overwrite the whole buffer with a poison byte and refill it. The token
 * stream (kind, text, offset, overlong, error) must equal a single-chunk parse. Public header only. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jpull/jpull.h"

#define NELEM(a) (sizeof(a) / sizeof((a)[0]))
enum { BUF = 128, TR = 4096, DOC = 120 };

static size_t g_sz[DOC];
static unsigned char g_scr[256];
static unsigned char g_buf[BUF];
static char g_ref[TR], g_got[TR];

typedef struct {
    char *out;
    size_t n;
} sink_t;

static void emit(sink_t *k, const jpull_tok_t *tk) {
    size_t i;
    int w = snprintf(k->out + k->n, TR - k->n - 1, "%d@%llu/%d/%d/%zu:", (int)tk->kind, (unsigned long long)tk->offset,
                     (int)tk->err, tk->overlong ? 1 : 0, tk->text.len);
    k->n += w > 0 ? (size_t)w : 0;
    for (i = 0; i < tk->text.len && k->n + 4 < TR; i++) {
        k->n += (size_t)snprintf(k->out + k->n, 4, "%02x", (unsigned char)tk->text.ptr[i]);
    }
    k->out[k->n++] = ' ';
    k->out[k->n] = '\0';
}

/* Drains tokens until NEED_MORE (returns true) or the stream ends (false). */
static bool drain(jpull_t *p, sink_t *k) {
    jpull_tok_t tk;
    size_t guard;
    for (guard = 0; guard < 1000; guard++) {
        jpull_kind_t kind = jpull_next(p, &tk);
        if (kind == JP_NEED_MORE) return true;
        emit(k, &tk);
        if (kind == JP_END || kind == JP_ERROR) return false;
    }
    return false;
}

typedef struct {
    size_t cap;
    jpull_limits_t lim;
} cfg_t;

static bool start(jpull_t *p, const cfg_t *c, sink_t *k, char *out) {
    k->out = out;
    k->n = 0;
    out[0] = '\0';
    return jpull_init(p, g_scr, c->cap, &c->lim);
}

static void reference(core_str_t doc, const cfg_t *c) {
    jpull_t p;
    sink_t k;
    if (!start(&p, c, &k, g_ref)) return;
    (void)drain(&p, &k);
    if (jpull_feed(&p, doc, true)) (void)drain(&p, &k);
}

/* Pieces: sizes in `sz` (cycled; the last piece takes the rest). Every piece goes through the same buffer. */
static bool one_buffer(core_str_t doc, const cfg_t *c, const size_t *sz, size_t nsz) {
    jpull_t p;
    sink_t k;
    size_t at = 0, i = 0;
    bool more;
    if (!start(&p, c, &k, g_got)) return false;
    more = drain(&p, &k);
    while (more) {
        size_t n = i < nsz ? sz[i] : doc.len - at;
        bool last;
        i++;
        if (n > doc.len - at) n = doc.len - at;
        last = at + n == doc.len;
        memset(g_buf, 0xA5, sizeof g_buf);
        memcpy(g_buf, doc.ptr + at, n);
        if (!jpull_feed(&p, (core_str_t){(const char *)g_buf, n}, last)) return false;
        at += n;
        more = drain(&p, &k);
        memset(g_buf, 0xA5, sizeof g_buf);
    }
    return true;
}

static const cfg_t k_cfgs[] = {
    {0, {64, SIZE_MAX, false}}, {1, {64, SIZE_MAX, false}}, {3, {64, SIZE_MAX, false}}, {5, {64, SIZE_MAX, false}},
    {64, {64, SIZE_MAX, false}}, {0, {64, SIZE_MAX, true}}, {1, {64, SIZE_MAX, true}}, {3, {64, SIZE_MAX, true}},
    {5, {64, SIZE_MAX, true}},  {64, {64, SIZE_MAX, true}}, {64, {64, 3, true}},
};

/* All splits of one document: sizes 1, 2, 3 and every two-piece split; under every config. */
static void check_doc(ctest_t *t, const char *doc) {
    core_str_t d = {doc, strlen(doc)};
    size_t ci, cut, bad = 0;
    for (ci = 0; ci < NELEM(k_cfgs); ci++) {
        size_t w;
        reference(d, &k_cfgs[ci]);
        for (w = 1; w <= 3; w++) {
            size_t j;
            for (j = 0; j < DOC; j++) g_sz[j] = w;
            if (!one_buffer(d, &k_cfgs[ci], g_sz, DOC) || strcmp(g_ref, g_got) != 0) {
                bad++;
                if (bad == 1) (void)fprintf(stderr, "FAIL w=%zu cfg=%zu doc=%s\n ref=%s\n got=%s\n", w, ci, doc, g_ref, g_got);
            }
        }
        for (cut = 0; cut <= d.len; cut++) {
            if (!one_buffer(d, &k_cfgs[ci], &cut, 1) || strcmp(g_ref, g_got) != 0) {
                bad++;
                if (bad == 1) (void)fprintf(stderr, "FAIL cut=%zu cfg=%zu doc=%s\n ref=%s\n got=%s\n", cut, ci, doc, g_ref, g_got);
            }
        }
    }
    CHECK(t, g_ref[0] != '\0');
    CHECK_EQ_U64(t, bad, 0);
}

/* Fragments: each escape kind, each neighbour (escape, 2/3/4-byte UTF-8, plain). */
static const char *const k_frag[] = {
    "\\\"", "\\\\", "\\/", "\\b", "\\f", "\\n", "\\r", "\\t", "\\u0041", "\\u00e9", "\\u0000", "\\ud83d\\ude00",
    "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "x",
};

static void pair_forms(ctest_t *t, const char *a, const char *b) {
    char d[DOC];
    (void)snprintf(d, sizeof d, "\"%s%s\"", a, b);
    check_doc(t, d);
    (void)snprintf(d, sizeof d, "{\"%s%s\":\"%s%s\"}", a, b, b, a);
    check_doc(t, d);
    (void)snprintf(d, sizeof d, "[\"%s%s\",-12.5e3,true,\"%s\",null,12]", a, b, a);
    check_doc(t, d);
}

static void t_every_pair_through_one_buffer(ctest_t *t) {
    size_t i, j;
    for (i = 0; i < NELEM(k_frag); i++) {
        for (j = 0; j < NELEM(k_frag); j++) pair_forms(t, k_frag[i], k_frag[j]);
    }
}

static void t_scalars_and_errors_through_one_buffer(ctest_t *t) {
    static const char *const k_docs[] = {
        "12", "-0.5e+7", "[1,2]", "{\"a\":[true,false,null]}", " [ 1 , \"\\n\" ] ", "\"\\ud83d\\ude00\"",
        "\"\\ud83d\"", "\"\\ude00\"", "\"\\q\"", "\"\xc3\"", "\"\xc0\xaf\"", "\"\xed\xa0\x80\"", "\"\xf4\x90\x80\x80\"",
        "\"\\u12g4\"", "\"a\x01\"", "[1,]", "1e", "tru", "[\"\\\\\\\"\"", "\"\\u00e9\\u00e9\xe2\x82\xac\"x",
    };
    size_t i;
    for (i = 0; i < NELEM(k_docs); i++) check_doc(t, k_docs[i]);
}

static void t_poisoned_buffer_between_chunks(ctest_t *t) {
    jpull_t p;
    jpull_tok_t tk;
    CHECK(t, jpull_init(&p, g_scr, 16, NULL));
    CHECK_EQ_I64(t, jpull_next(&p, &tk), JP_NEED_MORE);
    memcpy(g_buf, "\"\\", 2);
    CHECK(t, jpull_feed(&p, (core_str_t){(const char *)g_buf, 2}, false));
    CHECK_EQ_I64(t, jpull_next(&p, &tk), JP_NEED_MORE);
    CHECK_EQ_U64(t, tk.offset, 2);
    memset(g_buf, 0xA5, 2);
    memcpy(g_buf, "n\xc3", 2);
    CHECK(t, jpull_feed(&p, (core_str_t){(const char *)g_buf, 2}, false));
    CHECK_EQ_I64(t, jpull_next(&p, &tk), JP_NEED_MORE);
    memset(g_buf, 0xA5, 2);
    memcpy(g_buf, "\xa9\"", 2);
    CHECK(t, jpull_feed(&p, (core_str_t){(const char *)g_buf, 2}, true));
    CHECK_EQ_I64(t, jpull_next(&p, &tk), JP_STRING);
    CHECK_EQ_U64(t, tk.text.len, 3);
    CHECK(t, memcmp(tk.text.ptr, "\n\xc3\xa9", 3) == 0);
    CHECK_EQ_I64(t, jpull_next(&p, &tk), JP_END);
}

CTEST_SUITE("reuse",
    {"every_pair_through_one_buffer", t_every_pair_through_one_buffer},
    {"scalars_and_errors_through_one_buffer", t_scalars_and_errors_through_one_buffer},
    {"poisoned_buffer_between_chunks", t_poisoned_buffer_between_chunks})
