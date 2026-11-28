/* lib/fmt/jw/jw.h: moved from annas-c 6e31d86 json/json.h (the streaming writer part) and json/src/writer.c.
 * Level L3. Deps: //lib/base/core:core, //lib/fmt/jutf8:jutf8 (UTF-8 validity of strings and keys).
 * Does not depend on jdom. Reuse: lockers, fiscal, stock, annas-c.
 *
 * Deviation from the pure move: json_w_number_text (internal to annas-c json) is declared here because the
 * DOM serialiser in jdom, now in another module, needs to emit verbatim number text.
 */
#ifndef LIB_FMT_JW_JW_H
#define LIB_FMT_JW_JW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/base/core/buf.h"
#include "lib/base/core/str.h"

/* Hard cap. */
#define JSON_MAX_DEPTH ((size_t)64)

/* ---- Streaming writer into a core_buf_t, compact output.
 *   Strings: `"` -> \" , `\` -> \\ , every byte < 0x20 -> \u00xx (lower-case hex, so newline is \u000a),
 *   everything else (including 0x7f, '/', and valid multi-byte UTF-8) verbatim. Invalid UTF-8 in a string or
 *   key is a writer error (same validity rules as the parser). Integers in decimal ("-9223372036854775808"
 *   for INT64_MIN). Commas and colons are emitted automatically.
 *   Misuse puts the writer into a sticky error state in which later calls do nothing: a value where an object
 *   needs a key, a key outside an object or twice in a row, ending the wrong container kind or with a
 *   key pending or with nothing open, a second root value, nesting deeper than JSON_MAX_DEPTH.
 *   json_w_ok is also false once the buffer has overflowed. ---- */
typedef struct {
    core_buf_t *buf;
    size_t depth;
    unsigned char kind[JSON_MAX_DEPTH]; /* implementation use */
    unsigned char flags[JSON_MAX_DEPTH];
    bool root_done;
    bool failed;
} json_writer_t;

/* Starts a writer over `b` (nothing is written yet). Returns false if w or b is NULL; then, if w is
 * non-NULL, it is left in the error state (json_w_ok false), never uninitialised. */
bool json_w_init(json_writer_t *w, core_buf_t *b);
void json_w_begin_object(json_writer_t *w);
void json_w_end_object(json_writer_t *w);
void json_w_begin_array(json_writer_t *w);
void json_w_end_array(json_writer_t *w);
void json_w_key(json_writer_t *w, core_str_t key);
void json_w_string(json_writer_t *w, core_str_t s);
void json_w_i64(json_writer_t *w, int64_t v);
void json_w_u64(json_writer_t *w, uint64_t v);
void json_w_bool(json_writer_t *w, bool v);
void json_w_null(json_writer_t *w);

/* No error so far and the buffer has not overflowed (false for NULL). */
bool json_w_ok(const json_writer_t *w);
/* json_w_ok and exactly one complete root value has been written with every container closed. */
bool json_w_done(const json_writer_t *w);

/* Appends verbatim number text as a value (used by jdom's json_write; the text must be a valid JSON number). */
void json_w_number_text(json_writer_t *w, core_str_t text);

#endif
