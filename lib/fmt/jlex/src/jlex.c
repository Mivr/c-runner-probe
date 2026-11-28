/* lib/fmt/jlex/src/jlex.c: byte-level JSON token scanner (strings, numbers, literals); split from jpull (L071).
 * One input byte at a time through a small state machine; the decisions and error offsets are jdom's. */
#include "lib/fmt/jlex/jlex.h"

#include "lib/base/core/parse.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jpnum/jpnum.h"
#include "lib/fmt/jutf8/jutf8.h"

typedef enum { L_IDLE, L_STR, L_ESC, L_HEX, L_LOW, L_UTF8, L_LIT, L_NUM } lx_st_t;

enum { GO = JLEX_MORE }; /* internal result of a byte step: consumed, unit not complete */

typedef struct {
    unsigned char *scratch;
    size_t cap, str_eff, len;  /* scratch capacity, decoded-string limit, bytes of the current text */
    uint64_t tok_off, mark;    /* unit offset (error offset after a failure), start of the current character */
    uint32_t cp, lo;
    unsigned char ubuf[4], have, need, hexn, litpos;
    unsigned char st, err, litk, num; /* lx_st_t, jlex_err_t, jlex_res_t, jpnum_t */
    bool limit_first;
} lx_t;

_Static_assert(sizeof(lx_t) <= sizeof(jlex_t), "jlex_t too small");
_Static_assert(_Alignof(lx_t) <= _Alignof(jlex_t), "jlex_t alignment");

static bool in_range(uint32_t v, uint32_t lo, uint32_t hi) { return v >= lo && v <= hi; }

static jlex_res_t fail(lx_t *s, jlex_err_t e, uint64_t off) {
    s->err = (unsigned char)e;
    s->tok_off = off;
    return JLEX_ERR;
}

/* Appends n validated bytes to the current text; a text longer than the limit or the scratch is an error. */
static jlex_res_t put_bytes(lx_t *s, const unsigned char *b, size_t n) {
    size_t i;
    if (n > s->str_eff - s->len) return fail(s, s->limit_first ? JLEX_E_LIMIT : JLEX_E_NOMEM, s->tok_off);
    for (i = 0; i < n; i++) {
        s->scratch[s->len + i] = b[i];
    }
    s->len += n;
    return GO;
}

/* ---- strings ---- */

static jlex_res_t end_str(lx_t *s) {
    s->st = L_IDLE;
    return JLEX_STR;
}

/* Bytes a UTF-8 sequence starting with lead byte c needs before it can be judged (1: c cannot lead a sequence). */
static unsigned char utf8_need(unsigned char c) { return c < 0xC2 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

static jlex_res_t utf8_check(lx_t *s) {
    if (s->have < s->need) {
        s->st = L_UTF8;
        return GO;
    }
    if (json_utf8_seq_len(s->ubuf, s->need) == 0) return fail(s, JLEX_E_UTF8, s->mark);
    s->st = L_STR;
    return put_bytes(s, s->ubuf, s->need);
}

static jlex_res_t str_byte(lx_t *s, unsigned char c, uint64_t o) {
    if (c == '"') return end_str(s);
    s->mark = o;
    if (c == '\\') {
        s->st = L_ESC;
        return GO;
    }
    if (c < 0x20) return fail(s, JLEX_E_SYNTAX, o);
    s->ubuf[0] = c;
    s->have = 1;
    s->need = utf8_need(c);
    return utf8_check(s);
}

static jlex_res_t utf8_byte(lx_t *s, unsigned char c, uint64_t o) {
    (void)o;
    s->ubuf[s->have++] = c;
    return utf8_check(s);
}

/* The byte a one-letter escape stands for, or 0. */
static unsigned char simple_escape(unsigned char c) {
    static const char in[] = "\"\\/bfnrt", out[] = "\"\\/\b\f\n\r\t";
    size_t i;
    for (i = 0; in[i] != '\0'; i++) {
        if (in[i] == (char)c) return (unsigned char)out[i];
    }
    return 0;
}

static jlex_res_t esc_byte(lx_t *s, unsigned char c, uint64_t o) {
    unsigned char r;
    if (c == 'u') {
        s->st = L_HEX;
        s->hexn = 0;
        s->cp = 0;
        return GO;
    }
    r = simple_escape(c);
    if (r == 0) return fail(s, JLEX_E_SYNTAX, o);
    s->st = L_STR;
    return put_bytes(s, &r, 1);
}

/* Writes code point cp as UTF-8 into b; returns the byte count. */
static size_t encode(uint32_t cp, unsigned char *b) {
    if (cp < 0x80) {
        b[0] = (unsigned char)cp;
        return 1;
    }
    if (cp < 0x800) {
        b[0] = (unsigned char)(0xC0 | (cp >> 6));
        b[1] = (unsigned char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        b[0] = (unsigned char)(0xE0 | (cp >> 12));
        b[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (unsigned char)(0x80 | (cp & 0x3F));
        return 3;
    }
    b[0] = (unsigned char)(0xF0 | (cp >> 18));
    b[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
    b[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
    b[3] = (unsigned char)(0x80 | (cp & 0x3F));
    return 4;
}

static jlex_res_t put_cp(lx_t *s) {
    unsigned char b[4];
    size_t n = encode(s->cp, b);
    s->st = L_STR;
    return put_bytes(s, b, n);
}

static jlex_res_t hex_byte(lx_t *s, unsigned char c, uint64_t o) {
    int v = core_parse_hex_nibble((char)c);
    if (v < 0) return fail(s, JLEX_E_SYNTAX, o);
    s->cp = (s->cp << 4) | (uint32_t)v;
    s->hexn++;
    if (s->hexn < 4) return GO;
    if (in_range(s->cp, 0xD800, 0xDBFF)) {
        s->st = L_LOW;
        s->hexn = 0;
        s->lo = 0;
        return GO;
    }
    if (in_range(s->cp, 0xDC00, 0xDFFF)) return fail(s, JLEX_E_UTF8, s->mark);
    return put_cp(s);
}

/* After a high surrogate escape: exactly "\\uDC00".."\\uDFFF" must follow, else the high escape is the error.
 * hexn counts the bytes of that second escape seen so far (0 and 1: the backslash and the u). */
static jlex_res_t low_byte(lx_t *s, unsigned char c, uint64_t o) {
    int v = core_parse_hex_nibble((char)c);
    (void)o;
    if (s->hexn < 2 ? c != (s->hexn == 0 ? '\\' : 'u') : v < 0) return fail(s, JLEX_E_UTF8, s->mark);
    if (s->hexn++ >= 2) {
        s->lo = (s->lo << 4) | (uint32_t)v;
    }
    if (s->hexn < 6) return GO;
    if (!in_range(s->lo, 0xDC00, 0xDFFF)) return fail(s, JLEX_E_UTF8, s->mark);
    s->cp = 0x10000 + ((s->cp & 0x3FF) << 10) + (s->lo & 0x3FF);
    return put_cp(s);
}

/* ---- literals ---- */

static jlex_res_t lit_byte(lx_t *s, unsigned char c, uint64_t o) {
    const char *rest = s->litk == JLEX_TRUE ? "rue" : s->litk == JLEX_FALSE ? "alse" : "ull";
    if (c != (unsigned char)rest[s->litpos]) return fail(s, JLEX_E_SYNTAX, o);
    s->litpos++;
    if (rest[s->litpos] != '\0') return GO;
    s->st = L_IDLE;
    return (jlex_res_t)s->litk;
}

/* ---- numbers ---- */

static jlex_res_t num_put(lx_t *s, unsigned char c) {
    if (s->len >= s->cap) return fail(s, JLEX_E_NOMEM, s->tok_off);
    s->scratch[s->len++] = c;
    return GO;
}

/* The byte that ends a number is not part of it: the caller reads it again. */
static jlex_res_t num_byte(lx_t *s, unsigned char c, uint64_t o) {
    jpnum_t n = jpnum_next((jpnum_t)s->num, c);
    if (n == JPNUM_BAD) return fail(s, JLEX_E_NUMBER, o);
    if (n == JPNUM_END) {
        s->st = L_IDLE;
        return JLEX_NUM;
    }
    s->num = (unsigned char)n;
    return num_put(s, c);
}

/* ---- public API ---- */

typedef jlex_res_t (*step_fn)(lx_t *, unsigned char, uint64_t);

static const step_fn k_step[] = {
    [L_STR] = str_byte, [L_ESC] = esc_byte, [L_HEX] = hex_byte, [L_LOW] = low_byte, [L_UTF8] = utf8_byte,
    [L_LIT] = lit_byte, [L_NUM] = num_byte,
};

void jlex_init(jlex_t *lx, void *scratch, size_t cap, size_t max_string) {
    bool lim_first = max_string < cap;
    *(lx_t *)lx = (lx_t){.scratch = scratch,
                         .cap = cap,
                         .str_eff = lim_first ? max_string : cap,
                         .limit_first = lim_first};
}

void jlex_str(jlex_t *lx, uint64_t off) {
    lx_t *s = (lx_t *)lx;
    s->tok_off = off;
    s->len = 0;
    s->st = L_STR;
}

jlex_res_t jlex_num(jlex_t *lx, unsigned char c, uint64_t off) {
    lx_t *s = (lx_t *)lx;
    s->tok_off = off;
    s->len = 0;
    s->num = (unsigned char)jpnum_start(c);
    s->st = L_NUM;
    return num_put(s, c);
}

void jlex_lit(jlex_t *lx, unsigned char c, uint64_t off) {
    lx_t *s = (lx_t *)lx;
    s->tok_off = off;
    s->litk = c == 't' ? JLEX_TRUE : c == 'f' ? JLEX_FALSE : JLEX_NULL;
    s->litpos = 0;
    s->st = L_LIT;
}

bool jlex_active(const jlex_t *lx) { return ((const lx_t *)lx)->st != L_IDLE; }

jlex_res_t jlex_byte(jlex_t *lx, unsigned char c, uint64_t off) {
    lx_t *s = (lx_t *)lx;
    return k_step[s->st](s, c, off);
}

jlex_res_t jlex_end(jlex_t *lx, uint64_t total) {
    lx_t *s = (lx_t *)lx;
    if (s->st == L_NUM) {
        if (!jpnum_complete((jpnum_t)s->num)) return fail(s, JLEX_E_NUMBER, total);
        s->st = L_IDLE;
        return JLEX_NUM;
    }
    if (s->st == L_LOW || s->st == L_UTF8) return fail(s, JLEX_E_UTF8, s->mark);
    return fail(s, JLEX_E_SYNTAX, total);
}

core_str_t jlex_text(const jlex_t *lx) {
    const lx_t *s = (const lx_t *)lx;
    return (core_str_t){(const char *)s->scratch, s->len};
}

uint64_t jlex_off(const jlex_t *lx) { return ((const lx_t *)lx)->tok_off; }

jlex_err_t jlex_err(const jlex_t *lx) { return (jlex_err_t)((const lx_t *)lx)->err; }
