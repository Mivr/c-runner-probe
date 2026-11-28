/* lib/fmt/jnum/jnum.h: split from lib/fmt/jdom (L074): JSON number scanning and checked integer conversion.
 * Level L3. Deps: //lib/base/core:core. Reuse: jdom (the DOM parser and json_get_i64 / json_get_u64).
 *
 * Grammar scanned: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)? (RFC 8259). A float or an exponent literal
 * scans fine; only INTEGER literals convert.
 */
#ifndef LIB_FMT_JNUM_JNUM_H
#define LIB_FMT_JNUM_JNUM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/base/core/str.h"

/* Scans one number in s[0..n) starting at `start`, which is < n and is '-' or a digit. On success returns true
 * and `*end` is the offset just past the number. On failure returns false and `*err` is the offset where a
 * required digit is missing: after `-` a digit is required; after a leading `0` a following digit is an error
 * (reported at that digit); after `.` and after `e`/`E`[+-] a digit is required; the offset is n at the end of
 * the input. A byte that merely cannot follow a complete number (`1x`, `1.5.2`) ends the number: not an error here.
 * The unused out-parameter is untouched. */
bool jnum_scan(const unsigned char *s, size_t n, size_t start, size_t *end, size_t *err);

/* Checked conversions of the text of a number that jnum_scan accepted (non-empty). Only INTEGER literals
 * convert: -?(0|[1-9][0-9]*) with no fraction and no exponent ("1.0", "1e2", "0.0" all fail). jnum_to_i64
 * accepts [INT64_MIN, INT64_MAX] (so "-0" is 0). jnum_to_u64 accepts [0, UINT64_MAX] and rejects every
 * literal starting with '-', including "-0". Out-of-range fails; `*out` is untouched on failure; `out` is non-NULL. */
bool jnum_to_i64(core_str_t text, int64_t *out);
bool jnum_to_u64(core_str_t text, uint64_t *out);

#endif
