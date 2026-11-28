/* Tests for jpull.h: differential against jdom over the string literals of jdom's own tests (part c of 3; each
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
    S("high_surrogate_then_no_low_escape"), S("ignored"), S("in"), S("inf"), S("input_size_at_the_hard_cap"),
    S("input_size_boundaries"), S("input_size_wins_over_other_errors"), S("integer_range_edges"),
    S("invalid_bytes_outside_strings_are_syntax"), S("invalid_corpus_numbers"), S("invalid_corpus_syntax"),
    S("invalid_corpus_utf8"), S("invalid_limits"), S("invalid_start_byte_beats_element_limit"),
    S("invalid_utf8_in_strings"), S("iustfnoa"), S("json_complexity"), S("junk_after_complete_number_is_syntax"),
    S("k"), S("k2"), S("k\xc3\xa9y"), S("key"), S("kk"), S("later_continuation_bytes"), S("leading_zeros_rejected"),
    S("limits"), S("limits_default_values"), S("literal_errors"), S("literals"), S("lone_surrogate_escapes"),
    S("long_number"), S("long_number_text"), S("long_string"), S("m"), S("many_elements_and_members"),
    S("minus_needs_a_digit"), S("misaligned_arena_base"), S("n"), S("n^"), S("n^an"), S("n^il"), S("nan"),
    S("negative_zero_conversions"), S("ner"), S("nested_arrays"), S("nested_cap"), S("nested_navigation"),
    S("nested_over_cap"), S("nil"), S("nomem_degenerate_arenas"), S("nomem_restores_arena_and_allows_reuse"),
    S("nomem_sweeps"), S("non_integer_literals_do_not_convert"), S("non_json_whitespace"), S("not_a_number_start"),
    S("nu"), S("nu^"), S("nu^x"), S("nul"), S("nulL"), S("nul^"), S("nul^L"), S("nul^x"), S("nul_byte_in_input"),
    S("null"), S("null ^null"), S("null null"), S("null\n\n0"), S("null\n\n^0"), S("null\r"), S("null\t\r\n "),
    S("null^l"), S("null^null"), S("null^x"), S("null_handles"), S("null_out_parameters"), S("nulll"), S("nullnull"),
    S("nullx"), S("nulx"), S("number"), S("number_ends_at_input_end"), S("number_text_preserved_verbatim"),
    S("numbers_inside_containers"), S("nux"), S("object_keys_with_nul"), S("object_lookup"),
    S("object_members_in_source_order"), S("object_structure_errors"), S("one"), S("optional_arguments"),
    S("parse_arguments"), S("plain_strings"), S("pre:"), S("pre:{\"a\":1}{\"a\":1}"), S("prefix_keys"),
    S("prior_allocations_untouched"), S("q\"\\"), S("raw_control_bytes_rejected"), S("raw_utf8_passthrough"),
    S("repeated_key_every_order_of_mixed_lengths"), S("repeated_key_every_order_of_seven"),
    S("repeated_key_in_long_objects"), S("repeated_key_is_per_object"), S("rfc8259_examples"),
    S("root_scalars_of_every_type"), S("roundtrip"), S("s"), S("second"), S("second_byte_ranges"),
    S("second_root_value_writes_nothing"), S("siblings_are_independent"), S("simple_escapes"),
    S("single_element_array"), S("single_quotes_are_not_strings"), S("small_integers"), S("string"),
    S("string_limit_applies_to_keys_and_each_string"), S("string_limit_boundaries"),
    S("string_limit_counts_decoded_bytes"), S("string_limit_default_is_1_mib"), S("success_resets_error_offset"),
    S("surrogate_pairs"), S("survivor_input"), S("survivor_keys"), S("survivor_text"), S("syntax"), S("t"), S("t^"),
    S("text_lives_in_the_arena"), S("tr"), S("trU"), S("tr^"), S("tr^U"), S("tr^x"), S("trailing_garbage"),
    S("tree_alternating_and_zigzag"), S("tree_ascending_and_descending"), S("tree_every_prefix"),
    S("tree_every_repeat_of_every_prefix"), S("tree_seeded_random"), S("tru"), S("tru e"), S("tru^"), S("tru^ e"),
    S("tru^x"), S("true"), S("true ^false"), S("true false"), S("true,"), S("true1"), S("true^,"), S("true^1"),
    S("true^_"), S("true^e"), S("true^true"), S("true_"), S("truee"), S("truetrue"),
    S("truncated_sequence_after_the_input"), S("truncated_unicode_escapes"), S("truncated_utf8_at_eof"), S("trux"),
    S("trx"), S("two_documents_share_an_arena"), S("u"), S("undefined"), S("unicode_escapes_by_encoded_length"),
    S("unterminated_strings"), S("utf8"), S("v\xc3\xa9"), S("valid_and_invalid_are_distinguished"),
    S("valid_corpus_canonical_forms"), S("value"), S("value_without_key_writes_nothing"), S("w"),
    S("whitespace_around_root"), S("whitespace_inside_containers"), S("wide_distinct"), S("wide_repeat_last"),
    S("write_appends_after_existing_content"), S("write_arguments"), S("write_deep_nesting"), S("write_exact_output"),
    S("write_overflow_boundary"), S("write_subtrees"), S("write_wide_documents"), S("writer_deep_document_parses"),
    S("writer_document_equals_dom_write"), S("writer_numbers_survive_a_parse"), S("writer_strings_survive_a_parse"),
    S("writer_truncated_utf8_after_the_string"), S("writer_wide"), S("wrong_type_accessors"), S("x"),
    S("x+.}]:,'NTF/ \\\x01\x7f\x80\xff"), S("x\"y\\z/w"), S("xyz"), S("yes"), S("z"), S("zz"), S("{"), S("{ "),
    S("{ \"a\" "), S("{ \"a\" \n:\t 7 , \"b\"\r:\r8 }"), S("{ \"a\" ^"), S("{ ^"), S("{'a':1}"), S("{,\"a\":1}"),
    S("{,}"), S("{1:1}"), S("{1}"), S("{[]:1}"), S("{\"/\":1,\"\\/\":2}"), S("{\"/\":1,^\"\\/\":2}"),
    S("{\"Image\":{\"Width\":800,\"Height\":600,\"Title\":\"View from 15th Floor\",\"Thumbnail\":{\"Url\":"),
    S("{\"\":1,\"\":2}"), S("{\"\":1,\"a\":2}"), S("{\"\":1,^\"\":2}"), S("{\"\":1}"),
    S("{\"\\\\\":1,\"\\u005c\":2}"), S("{\"\\\\\":1,^\"\\u005c\":2}"), S("{\"\\^x\":1}"),
    S("{\"\\u0061\":1,\"\\u0061\":2}"), S("{\"\\u0061\":1,\"a\":2}"), S("{\"\\u0061\":1,^\"\\u0061\":2}"),
    S("{\"\\u0061\":1,^\"a\":2}"), S("{\"\\u00e9\":1,\"\\u00e8\":2}"), S("{\"\\u00e9\":1,\"\xc3\xa9\":2}"),
    S("{\"\\u00e9\":1,^\"\xc3\xa9\":2}"), S("{\"\\u00e9\":1}"), S("{\"\\uD83D\\xDE00\":1}"),
    S("{\"\\uD83DxuDE00\":1}"), S("{\"\\ud800\":1}"), S("{\"\\ud83d\\uZZZZ\":1}"),
    S("{\"\\ud83d\\ude00\":1,\"\xf0\x9f\x98\x80\":2}"), S("{\"\\ud83d\\ude00\":1,^\"\xf0\x9f\x98\x80\":2}"),
    S("{\"\\x\":1}"), S("{\"\xc3\xa9\":1,\"\\u00E9\":2}"), S("{\"\xc3\xa9\":1,\"e\":2}"),
    S("{\"\xc3\xa9\":1,^\"\\u00E9\":2}"), S("{\"\xc3\xa9\":1}"), S("{\"\xff\":1}"), S("{\"^\\ud800\":1}"),
    S("{\"^\xff\":1}"), S("{\"a\""), S("{\"a\" 1}"), S("{\"a\" : "), S("{\"a\" : ^"), S("{\"a\" \"b\"}"),
    S("{\"a\" ^1}"), S("{\"a\" ^\"b\"}"), S("{\"a\",1}"), S("{\"a\"1}"), S("{\"a\":"), S("{\"a\":'b'}"),
    S("{\"a\":+1}"), S("{\"a\":,\"b\":1}"), S("{\"a\":-,\"b\":1}"), S("{\"a\":-^,\"b\":1}"), S("{\"a\":-^}"),
    S("{\"a\":-}"), S("{\"a\":01}"), S("{\"a\":0^1}"), S("{\"a\":1"), S("{\"a\":1 \"b\":2}"), S("{\"a\":1 ^\"b\":2}"),
    S("{\"a\":1,"), S("{\"a\":1,,\"b\":2}"), S("{\"a\":1,\"A\":2}"), S("{\"a\":1,\"\\u0061\":2}"),
    S("{\"a\":1,\"a \":2}"), S("{\"a\":1,\"a\":2,\"a\":3}"), S("{\"a\":1,\"a\":2}"), S("{\"a\":1,\"a\\\\\":2}"),
    S("{\"a\":1,\"ab\":2,\"abc\":3,\"A\":4,\"\":5,\" a\":6}"), S("{\"a\":1,\"ab\":2}"), S("{\"a\":1,\"abcd\":2}"),
    S("{\"a\":1,\"b\":"), S("{\"a\":1,\"b\":1,\"c\":1,\"b\":1}"), S("{\"a\":1,\"b\":1,\"c\":1,^\"b\":1}"),
    S("{\"a\":1,\"b\":2,\"a\":3,\"b\":4}"), S("{\"a\":1,\"b\":2,\"a\":3}"), S("{\"a\":1,\"b\":2,\"c\":3,\"d\":4}"),
    S("{\"a\":1,\"b\":2,\"c\":3}"), S("{\"a\":1,\"b\":2,^\"a\":3,\"b\":4}"), S("{\"a\":1,\"b\":2,^\"a\":3}"),
    S("{\"a\":1,\"b\":2}"), S("{\"a\":1,\"b\":^"), S("{\"a\":1,\"b\":{\"a\":2}}"),
    S("{\"a\":1,\"b\":{\"x\":1,\"x\":2}}"), S("{\"a\":1,\"b\":{\"x\":1,^\"x\":2}}"), S("{\"a\":1,\"b\"^}"),
    S("{\"a\":1,\"b\"}"), S("{\"a\":1,^"), S("{\"a\":1,^,\"b\":2}"), S("{\"a\":1,^\"\\u0061\":2}"),
    S("{\"a\":1,^\"a\":2,\"a\":3}"), S("{\"a\":1,^\"a\":2}"), S("{\"a\":1,^}"), S("{\"a\":1,}"), S("{\"a\":1.^}"),
    S("{\"a\":1.}"), S("{\"a\":1:2}"), S("{\"a\":1;"), S("{\"a\":1]"), S("{\"a\":1^"), S("{\"a\":1^:2}"),
    S("{\"a\":1^;"), S("{\"a\":1^]"), S("{\"a\":1^x}"), S("{\"a\":1e-^}"), S("{\"a\":1e-}"), S("{\"a\":1x}"),
    S("{\"a\":1}"), S("{\"a\":1} ^x"), S("{\"a\":1} x"), S("{\"a\":1},"), S("{\"a\":1}^,"), S("{\"a\":1}^{"),
    S("{\"a\":1}^}"), S("{\"a\":1}{"), S("{\"a\":1}}"), S("{\"a\"::1}"), S("{\"a\":[1,2,\"three\"]}"),
    S("{\"a\":[1,2]}"), S("{\"a\":[1,2^}"), S("{\"a\":[1,2}"), S("{\"a\":[1,\"x\\n\",null],\"\xc3\xa9\":true}"),
    S("{\"a\":[1,\"x\\u000a\",null],\"\xc3\xa9\":true}"), S("{\"a\":[1]}"), S("{\"a\":[]]"), S("{\"a\":[]^]"),
    S("{\"a\":[]}"), S("{\"a\":[^}"), S("{\"a\":[{\"a\":1}],\"b\":[{\"a\":1}]}"), S("{\"a\":[{\"b\":[{\"c\":1}]}]}"),
    S("{\"a\":[}"), S("{\"a\":\"\"}"), S("{\"a\":\"b"), S("{\"a\":\"b^"), S("{\"a\":^"), S("{\"a\":^'b'}"),
    S("{\"a\":^+1}"), S("{\"a\":^,\"b\":1}"), S("{\"a\":^1}"), S("{\"a\":^:1}"), S("{\"a\":^}"), S("{\"a\":nu^x}"),
    S("{\"a\":null,\"b\":true,\"c\":false}"), S("{\"a\":nux}"), S("{\"a\":tru^}"), S("{\"a\":tru}"), S("{\"a\":x}"),
    S("{\"a\":{"), S("{\"a\":{\"a\":1}}"), S("{\"a\":{\"a\":{"), S("{\"a\":{\"a\":{\"a\":{}}}}"),
    S("{\"a\":{\"b\":1,\"c\":2},\"a\":3}"), S("{\"a\":{\"b\":1,\"c\":2},^\"a\":3}"), S("{\"a\":{\"b\":1}"),
    S("{\"a\":{\"b\":1}^"), S("{\"a\":{\"b\":[1,{\"c\":null},\"x\"],\"d\":true},\"e\":[]}"),
    S("{\"a\":{\"b\":{\"c\":{\"d\":{}}}}}"), S("{\"a\":{\"x\":1,\"y\":2,\"x\":3},\"x\":1}"), S("{\"a\":{^"),
    S("{\"a\":{},\"b\":{},\"c\":[]}"), S("{\"a\":{}}"), S("{\"a\":}"), S("{\"a\"=1}"), S("{\"a\"\v:1}"), S("{\"a\"^"),
    S("{\"a\"^,1}"), S("{\"a\"^1}"), S("{\"a\"^=1}"), S("{\"a\"^\v:1}"), S("{\"a\"^}"), S("{\"a\"}"),
    S("{\"a\\\"\":1,\"a\\\"\":2}"), S("{\"a\\\"\":1,^\"a\\\"\":2}"),
    S("{\"a\\nb\":1,\"\\u00e9\":2,\"\\ud83d\\ude00\":3}"), S("{\"a\\nb\":1,\"a\\u000ab\":2}"),
    S("{\"a\\nb\":1,^\"a\\u000ab\":2}"), S("{\"a\\nb\":1}"), S("{\"a\\u0000\":1,\"a\":2}"),
    S("{\"a\\u0000\":1,\"a\\u0000\":2}"), S("{\"a\\u0000\":1,^\"a\\u0000\":2}"),
    S("{\"a\\u0000b\":1,\"a\":2,\"a\\u0000\":3}"), S("{\"a\\u0000b\":1,\"a\\u0000c\":2}"), S("{\"a\\u000ab\":1}"),
    S("{\"a\t\":1}"), S("{\"a^\t\":1}"), S("{\"ab\":\"abcd\"}"), S("{\"abc"), S("{\"abc\":[1,\"xy\"]}"),
    S("{\"abc\":\"abc\",\"def\":\"def\"}"), S("{\"abc^"), S("{\"abcd\":1}"),
    S("{\"abcdefghijklmnopqrstuvwxyz\":\"0123456789ABCDEFGHIJ\",\"k\xc3\xa9y\":[\"xyz\",1234567]}"),
    S("{\"b\":1,\"a\":2}"), S("{\"b\":{\"a\":1,\"b\":2},\"a\":{\"b\":1,\"a\":2},\"c\":[{\"a\":1},{\"a\":2}]}"),
    S("{\"b\":{\"a\":1},\"a\":1,\"b\":2}"), S("{\"k\":1,\"l\":2,\"m\":3,\"n\":4,\"o\":5,\"k\":6}"),
    S("{\"k\":1,\"l\":2,\"m\":3,\"n\":4,\"o\":5,^\"k\":6}"), S("{\"k\":1}"), S("{\"k\":\"\\uD83DxuDE00\"}"),
    S("{\"k\":\"\xc3\xa9\"}"), S("{\"k\":\"\xff\"}"), S("{\"k\":\"^\xff\"}"), S("{\"k\":\"v\",\"k2\":[\"v2\"]}"),
    S("{\"key\":[\"value\",1234567890123,{\"in\":\"ner\"}],\"k2\":\"v\\u00e9\"}"), S("{\"kk\":[\"abc\",-12.5e3]}"),
    S("{\"ok\":1,\"a\xe2\x82\":2}"), S("{\"ok\":1,\"a^\xe2\x82\":2}"), S("{\"one\":\"first\"}"),
    S("{\"x\":[1,{\"y\":\"z\"},[]],\"w\":7}"), S("{\"x\":[{\"a\":1,\"a\":1}]}"), S("{\"x\":[{\"a\":1,^\"a\":1}]}"),
    S("{\"y\":\"z\"}"), S("{\"z\":1,\"a\":2,\"m\":3}"), S("{\xc3\xa9\":1}"), S("{]"), S("{^"), S("{^'a':1}"),
    S("{^,\"a\":1}"), S("{^,}"), S("{^1:1}"), S("{^1}"), S("{^[]:1}"), S("{^\xc3\xa9\":1}"), S("{^]"), S("{^a:1}"),
    S("{^null:1}"), S("{^true:1}"), S("{^{}:1}"), S("{a:1}"), S("{null:1}"), S("{true:1}"), S("{{}:1}"), S("{}"),
    S("{} ^x"), S("{} ^{}"), S("{} ^}"), S("{} x"), S("{} {}"), S("{} }"), S("{}[]:,"), S("{}\n"), S("{}\xc3\xa9"),
    S("{}^\xc3\xa9"), S("{}^{}"), S("{}^}"), S("{}{}"), S("{}}"), S("}"), S("~"),
};

static void t_corpus_c(ctest_t *t) {
    size_t i;
    for (i = 0; i < NELEM(CORPUS); i++) {
        diff_one(t, CORPUS[i], NULL, NULL);
    }
    CHECK_EQ_U64(t, g_bad, 0);
}

CTEST_SUITE("diff_corpus_c", {"corpus_c", t_corpus_c})
