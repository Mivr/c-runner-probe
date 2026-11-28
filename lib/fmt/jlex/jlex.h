/* lib/fmt/jlex/jlex.h: byte-level JSON token scanner under jpull (split from lib/fmt/jpull, L071).
 * Level L3. Deps: //lib/base/core:core, //lib/fmt/jutf8:jutf8, //lib/fmt/jpnum:jpnum (the number grammar).
 * No allocation, no recursion, no mutable static data.
 *
 * jlex scans ONE lexical unit at a time, one input byte at a time: a string (escapes, \u surrogate pairs, strict
 * UTF-8 through jutf8), a number (-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?, text kept verbatim) or a literal
 * (true false null). It knows nothing about structure (brackets, commas, depth, schemas): that is jpull's job. The
 * caller owns the bytes and the offsets; jlex only stores them. Chunk boundaries do not exist at this level: the unit
 * stays open between calls of jlex_byte, so a unit that spans chunks needs nothing more than the scratch.
 *
 * ---- Usage (what jpull does) ------------------------------------------------------------------------------
 *     jlex_init(&lx, scratch, cap, max_string);
 *     jlex_str(&lx, off) / jlex_num(&lx, c, off) / jlex_lit(&lx, c, off);   // the unit starts at byte offset off
 *     while (jlex_active(&lx)) { r = jlex_byte(&lx, next_byte, its_offset); ... }
 *     r = jlex_end(&lx, total_bytes_fed);                                      // the input ended inside a unit
 * jlex_byte and jlex_end may only be called while jlex_active() is true. After JLEX_ERR the scanner must not be used
 * again except by jlex_init (jpull never does).
 *
 * ---- Results ------------------------------------------------------------------------------------------------
 *  - JLEX_MORE: the byte was consumed, the unit is not complete.
 *  - JLEX_STR: the closing quote was consumed; jlex_text is the DECODED bytes (may hold NULs, valid UTF-8);
 *    jlex_off is the opening quote's offset.
 *  - JLEX_NUM: the number is complete. The byte that completed it was NOT consumed: the caller reads it again.
 *    (From jlex_end the number is complete because the input ended.) jlex_text is the verbatim text, jlex_off the
 *    first byte. A number begun with jlex_num may already fail (JLEX_ERR, NOMEM) when the scratch is empty.
 *  - JLEX_TRUE, JLEX_FALSE, JLEX_NULL: the last letter was consumed; jlex_off is the first letter.
 *  - JLEX_ERR: jlex_err and jlex_off give the error and its byte offset, with jdom's decisions and offsets:
 *      JLEX_E_SYNTAX  bad escape, control byte in a string, wrong letter in a literal, unit cut off by the end;
 *      JLEX_E_LIMIT   a decoded string longer than max_string (offset: the opening quote), reported as soon as the
 *                     decoded length first exceeds the limit, in input order;
 *      JLEX_E_NOMEM   decoded string or number text longer than the scratch (offset: opening quote / first byte).
 *                     If both a LIMIT and a NOMEM apply to a string, max_string < cap gives LIMIT, else NOMEM;
 *      JLEX_E_UTF8    invalid UTF-8 (offset: first byte of the malformed sequence; a truncated one is reported at
 *                     its lead byte) or a lone surrogate \u escape (offset: the backslash of that escape);
 *      JLEX_E_NUMBER  malformed number (offset: the bad byte, or the total length when cut off mid-number).
 *    The numeric values equal jpull_err_t's JPULL_E_* of the same name.
 * jlex_text points into the scratch and is valid until the next jlex_ call. */
#ifndef LIB_FMT_JLEX_JLEX_H
#define LIB_FMT_JLEX_JLEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/base/core/str.h"

typedef enum { JLEX_MORE, JLEX_STR, JLEX_NUM, JLEX_TRUE, JLEX_FALSE, JLEX_NULL, JLEX_ERR } jlex_res_t;

typedef enum {
    JLEX_E_SYNTAX = 1,
    JLEX_E_LIMIT = 3,
    JLEX_E_NOMEM = 4,
    JLEX_E_UTF8 = 5,
    JLEX_E_NUMBER = 6
} jlex_err_t;

/* Inline state: the caller declares it, never touches the fields. */
typedef struct {
    uint64_t priv_[9];
} jlex_t;

/* scratch may be NULL only with cap 0. max_string: maximum decoded length of a string (SIZE_MAX: only cap limits it). */
void jlex_init(jlex_t *lx, void *scratch, size_t cap, size_t max_string);

void jlex_str(jlex_t *lx, uint64_t off);                           /* after the opening quote at off */
jlex_res_t jlex_num(jlex_t *lx, unsigned char c, uint64_t off);    /* c is '-' or a digit, at off */
void jlex_lit(jlex_t *lx, unsigned char c, uint64_t off);          /* c is 't', 'f' or 'n', at off */

bool jlex_active(const jlex_t *lx);                                /* a unit is open */
jlex_res_t jlex_byte(jlex_t *lx, unsigned char c, uint64_t off);   /* the next byte of the open unit */
jlex_res_t jlex_end(jlex_t *lx, uint64_t total);                   /* the input ended; total = bytes fed */

core_str_t jlex_text(const jlex_t *lx);
uint64_t jlex_off(const jlex_t *lx);
jlex_err_t jlex_err(const jlex_t *lx);

#endif
