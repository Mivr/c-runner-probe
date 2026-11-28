/* lib/fmt/jstr/jstr.h: split from lib/fmt/jdom (L074): JSON string scanning, validation and escape / UTF-8 decoding.
 * Level L3. Deps: //lib/base/core:core, //lib/fmt/jutf8:jutf8. Reuse: jdom (strings and object keys).
 *
 * Strings: input must be valid UTF-8 (no overlong forms, no surrogates U+D800..DFFF, nothing above U+10FFFF) and
 * must not contain raw bytes < 0x20. Escapes: \" \\ \/ \b \f \n \r \t and \uXXXX (hex digits of either case). A
 * \uD800..\uDBFF escape must be followed immediately by a \uDC00..\uDFFF escape and the pair decodes to one code
 * point (4 UTF-8 bytes); a lone high or low surrogate escape is an error. \u0000 is allowed and yields a NUL byte
 * inside the decoded string. The decoded string is UTF-8.
 */
#ifndef LIB_FMT_JSTR_JSTR_H
#define LIB_FMT_JSTR_JSTR_H

#include <stddef.h>

typedef enum {
    JSTR_OK = 0,
    JSTR_E_SYNTAX, /* bad escape letter (offset: the letter after the backslash), bad hex digit in \uXXXX (at that
                    * digit), raw control byte (at that byte), unterminated string (at n) */
    JSTR_E_UTF8,   /* invalid UTF-8 (offset: first byte of the malformed sequence), or a lone surrogate \u escape
                    * (offset: the backslash of that escape; for a high surrogate, the high one's backslash) */
    JSTR_E_LIMIT   /* decoded length > max_len (offset: the opening quote) */
} jstr_err_t;

/* The input bytes s[0..n). */
typedef struct {
    const unsigned char *s;
    size_t n;
} jstr_span_t;

/* The outputs of jstr_decode. On success `end` is the offset past the closing quote and `out_len` the decoded length
 * (escapes count as the UTF-8 bytes they decode to); `err` is untouched. On failure only `err` is written (the offset
 * described at jstr_err_t); `end` and `out_len` are untouched. */
typedef struct {
    size_t end;
    size_t out_len;
    size_t err;
} jstr_result_t;

/* Decodes the string in in.s[0..in.n) whose opening quote is in.s[start] (start < in.n). Results go to *res as
 * described at jstr_result_t. With dst != NULL the decoded bytes are written (dst has res->out_len room; they are not
 * NUL-terminated); with dst == NULL nothing is written (a counting pass). Nothing is read past in.s[in.n]. A decoded
 * length above max_len fails with JSTR_E_LIMIT as soon as it is reached. */
jstr_err_t jstr_decode(jstr_span_t in, size_t start, size_t max_len, char *dst, jstr_result_t *res);

#endif
