/* lib/fmt/jtok/jtok.h: split from lib/fmt/jdom (L074): the byte-level token helpers of the JSON parser.
 * Level L3. Deps: none (std only). Reuse: jdom.
 *
 * Whitespace is only space, \t, \n, \r. The first byte of a value selects its kind. A literal is `true`,
 * `false` or `null`, matched byte for byte.
 */
#ifndef LIB_FMT_JTOK_JTOK_H
#define LIB_FMT_JTOK_JTOK_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    JTOK_NONE = 0, /* not the first byte of a value */
    JTOK_NULL,     /* n */
    JTOK_BOOL,     /* t f */
    JTOK_NUMBER,   /* - 0..9 */
    JTOK_STRING,   /* " */
    JTOK_ARRAY,    /* [ */
    JTOK_OBJECT    /* { */
} jtok_kind_t;

/* The kind of value that starts with byte `c`. */
jtok_kind_t jtok_kind(unsigned char c);

/* The offset of the first byte of s[pos..n) that is not whitespace (n if none). pos <= n. */
size_t jtok_skip_ws(const unsigned char *s, size_t n, size_t pos);

/* Is s[pos] (pos < n) the byte `ch`? False at and past the end. */
bool jtok_byte_is(const unsigned char *s, size_t n, size_t pos, unsigned char ch);

/* The rest of a literal: text[0..len). */
typedef struct {
    const char *text;
    size_t len;
} jtok_rest_t;

/* The outputs of jtok_literal. On success `end` is written and `err` is untouched; on failure `err` is written and
 * `end` is untouched. */
typedef struct {
    size_t end;
    size_t err;
} jtok_lit_result_t;

/* Matches rest.text[0..rest.len) against s at `pos` (the offset just past the literal's first letter, which the
 * caller has already matched; pos <= n). True: res->end = pos + rest.len. False: res->err = the offset of the first
 * byte that differs, or n when the input ends first; the other result field is untouched. */
bool jtok_literal(const unsigned char *s, size_t n, size_t pos, jtok_rest_t rest, jtok_lit_result_t *res);

#endif
