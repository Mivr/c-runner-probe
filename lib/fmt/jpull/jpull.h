/* lib/fmt/jpull/jpull.h: streaming (pull) RFC 8259 tokenizer. New module.
 * Level L3. Deps: //lib/base/core:core (and //lib/fmt/jlex:jlex, the byte-level scanner, which uses //lib/fmt/jutf8:jutf8 for the UTF-8 check). NOT jdom.
 * Reuse: lockers (codes list, sync replies), fiscal, stock.
 *
 * No DOM, no allocation, no recursion, no mutable static data. The caller declares a `jpull_t` (240 bytes, at most 256),
 * a scratch buffer and feeds the document in chunks of any size (including empty ones). Cost is O(1) per input byte
 * and O(1) extra memory: a 64 KiB document needs `sizeof(jpull_t)` plus the scratch for ONE string or number.
 *
 * ---- Usage ------------------------------------------------------------------------------------------------
 *     jpull_init(&p, scratch, cap, NULL);
 *     for (;;) {
 *         switch (jpull_next(&p, &tok)) {
 *         case JP_NEED_MORE: jpull_feed(&p, next_chunk, is_last_chunk); break;
 *         case JP_END: / case JP_ERROR: return;
 *         default: use tok;
 *         }
 *     }
 *
 * ---- Grammar: the same decisions as jdom (lib/fmt/jdom/jdom.h), token for token --------------------------
 * A document is accepted by jpull (the stream ends with JP_END) iff jdom accepts it with the same depth limit,
 * ignoring only the limits jpull does not have (max_input, max_elements) and with ONE exception: repeated object
 * keys are not detected unless the object has a schema (below), because that needs memory. When jpull rejects a
 * document it reports the SAME error code (the numeric values of jpull_err_t equal jdom's json_err_t, one for
 * one) at the SAME byte offset as jdom, with the same rules:
 *  - whitespace is only space, \t, \n, \r; any value may be the root; empty or whitespace-only input is
 *    JPULL_E_SYNTAX at the input length; a BOM is JPULL_E_SYNTAX at offset 0; anything after the root value and
 *    trailing whitespace is JPULL_E_SYNTAX at its first byte.
 *  - strings and keys: strict UTF-8 (no overlong forms, surrogates or code points above U+10FFFF), raw bytes < 0x20
 *    rejected, escapes \" \\ \/ \b \f \n \r \t and \uXXXX (either case), surrogate pairs combined, lone surrogate
 *    escapes rejected, \u0000 allowed (a NUL byte in the decoded text).
 *  - numbers: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?, text kept verbatim.
 *  - literals: true false null, exactly.
 * Offsets (error offsets and token offsets) are ABSOLUTE byte offsets from the first byte ever fed (the sum of the
 * lengths of all earlier chunks plus the position in the current one), whatever the chunking.
 *
 * ---- Errors: jpull_err_t ------------------------------------------------------------------------------------
 * The values and the meaning of JPULL_OK .. JPULL_E_ARG are exactly jdom's json_err_t JSON_OK .. JSON_E_ARG (this
 * header cannot include jdom.h, which exports json_err_t, so the same values live under a jpull_ prefix and
 * nothing is duplicated under the same name). Offset rule: the offset of the FIRST byte that cannot continue a
 * valid document, or the total number of bytes fed when the input (marked `last`) ends too early.
 *  - JPULL_E_SYNTAX: structure, literal and string-escape errors, incomplete document at the end of input,
 *    trailing data; a repeated key in a schema'd object (offset: the opening quote of the SECOND occurrence).
 *  - JPULL_E_NUMBER: malformed number, same cases and offsets as JSON_E_NUMBER. No NUMBER token is produced for it.
 *  - JPULL_E_UTF8: invalid UTF-8 inside a string or key (offset: first byte of the malformed sequence, a truncated
 *    sequence is reported at its lead byte), or a lone surrogate \u escape (offset: the backslash of that escape,
 *    for a high surrogate whatever follows it).
 *  - JPULL_E_DEPTH: the opening bracket that would exceed limits.max_depth (offset: that bracket).
 *  - JPULL_E_LIMIT: a decoded string or key longer than limits.max_string. Offset: its opening quote. It is
 *    reported as soon as the decoded length first exceeds the limit (in input order), i.e. before any error that
 *    comes later in the same string.
 *  - JPULL_E_NOMEM: the scratch is too small: a decoded string or key longer than scratch_cap, or a number whose
 *    text is longer than scratch_cap. Offset: the opening quote (string, key) or the first byte (number). Detected
 *    as soon as the length first exceeds scratch_cap. If both a LIMIT and a NOMEM apply to the same string,
 *    max_string < scratch_cap gives LIMIT; otherwise NOMEM. A length equal to the limit or the capacity is fine.
 *    With limits.skip_overlong set there is no NOMEM at all (see Limits): such a token is validated and skipped.
 *  - JPULL_E_ARG: jpull_init failed (then every jpull_next of that jpull_t returns JP_ERROR with this code,
 *    offset 0), or jpull_next(NULL, ...).
 *  - JPULL_E_KEY: schema mode only, a key that is not declared (offset: its opening quote).
 *
 * ---- Tokens -------------------------------------------------------------------------------------------------
 * jpull_next returns the kind and stores the same token in *t (t may be NULL: the call still advances).
 *  - JP_BEGIN_OBJ, JP_END_OBJ, JP_BEGIN_ARR, JP_END_ARR: offset = the bracket; text is empty (len 0).
 *  - JP_KEY, JP_STRING: text = the DECODED bytes (may hold NULs, not NUL-terminated, valid UTF-8), offset = the
 *    opening quote. A KEY is a string in member-name position; commas and colons are not tokens.
 *  - JP_NUMBER: text = the verbatim number text (validated grammar only; no conversion), offset = its first byte.
 *    A number is complete only when the byte after it has been seen (or the input is `last`); then it is returned.
 *  - JP_TRUE, JP_FALSE, JP_NULL: offset = the first letter, text empty; returned as soon as the last letter is in.
 *  - JP_END: the document is complete and the input was `last`; offset = total bytes fed; t->err = JPULL_OK.
 *  - JP_NEED_MORE: every fed byte is consumed, no token is complete, and the input is not `last`: feed the next
 *    chunk. offset = total bytes fed so far. Calling jpull_next again without feeding returns it again.
 *  - JP_ERROR: t->err and t->offset as above; t->text empty.
 *  - t->overlong is false for every token, except with limits.skip_overlong (see Limits): a KEY, STRING or NUMBER
 *    that was longer than scratch_cap comes back with overlong == true and text == {NULL, 0} (its offset is as
 *    usual). A key or string of exactly scratch_cap bytes, or a number of exactly scratch_cap bytes, is stored
 *    and not overlong.
 * For every kind except KEY, STRING, NUMBER, t->text.len == 0. For every kind except JP_ERROR, t->err == JPULL_OK.
 * Tokens are produced in document order and each is returned as soon as it is complete: a token that ends in
 * the middle of a chunk is returned before the bytes after it are examined, and an error is reported by the call
 * that reaches the bad byte, after every token completed before that byte. A token that spans chunks is carried in
 * the scratch. Key and string text and number text point into the scratch or the current chunk and stay valid
 * only until the next call of jpull_next, jpull_feed or jpull_init on the same jpull_t. THE TOKEN STREAM
 * (kinds, texts, offsets, error) DOES NOT DEPEND ON HOW THE INPUT IS CHUNKED.
 * After JP_END and after JP_ERROR the state is sticky: every further jpull_next returns the same kind and the
 * same token (JP_END/JP_ERROR) forever, and jpull_feed returns false.
 *
 * ---- Feeding ------------------------------------------------------------------------------------------------
 * The parser is "hungry" after a successful jpull_init and whenever jpull_next last returned JP_NEED_MORE.
 * jpull_feed(p, chunk, last) succeeds (returns true) only when the parser is hungry, no earlier chunk was fed with
 * last == true, and the parser is not in the JP_END / JP_ERROR state; it then makes the parser not hungry until
 * jpull_next returns JP_NEED_MORE again. The chunk bytes must stay unchanged until that next JP_NEED_MORE, JP_END
 * or JP_ERROR. chunk.len may be 0 (chunk.ptr may then be NULL). It returns false, leaving the state unchanged, for
 * NULL p, chunk.ptr NULL with len > 0, and every case above. `last` = true says this chunk ends the input: an
 * incomplete document is then an error at the total length, a complete one ends with JP_END after its remaining
 * tokens. Without `last`, JP_END is never returned: a complete document still waits for more input or for `last`.
 *
 * ---- Limits and init ----------------------------------------------------------------------------------------
 * Nesting depth = number of containers open at once (`1` has depth 0, `[1]` depth 1), as in jdom. max_depth
 * 0..JPULL_DEPTH_CAP: a document of depth <= max_depth is accepted, a deeper one fails with JPULL_E_DEPTH.
 * max_depth 0 accepts scalars only. max_string: maximum DECODED length of any string or key (all other values,
 * including 0, are taken literally; SIZE_MAX means "only the scratch limits it"). jpull_init(p, scratch, cap,
 * lim) returns false (and p, if non-NULL, then yields JPULL_E_ARG as said above) for NULL p, scratch NULL with
 * cap > 0, or lim->max_depth > JPULL_DEPTH_CAP. lim NULL means jpull_limits_default(). cap may be 0 (then only
 * empty strings and no number can be read). The scratch must outlive the parse and stay untouched by the caller
 * except when a token's text has been fully used (the text is invalid after the next call).
 *
 * skip_overlong (limits field, default false; jpull_limits_default() and every existing caller keep today's
 * behaviour exactly): lets a parse go past a string, key or number it has no room to store, e.g. an ignored member
 * of any size. With it set:
 *  - a string or key whose decoded length, or a number whose raw length, exceeds scratch_cap is no longer
 *    JPULL_E_NOMEM. It is validated completely as without the flag (UTF-8, escapes, surrogates, number grammar,
 *    the same errors at the same offsets) and returned as its usual kind with overlong == true and
 *    text == {NULL, 0}. The part that did not fit is not stored, and the next token reuses the scratch.
 *  - max_string still applies to strings and keys, and its error JPULL_E_LIMIT (offset: the opening quote) comes
 *    as soon as the decoded length first exceeds it, in input order, whether or not that length is above
 *    scratch_cap. Numbers have no max_string limit.
 *  - in schema mode an overlong key is an undeclared key: JPULL_E_KEY at its opening quote, as soon as the key is
 *    complete.
 *  - jpull_schema returns false for a schema that declares a key longer than scratch_cap (it could never match).
 *  - scratch_cap 0 is valid: every non-empty string, key and number is then overlong.
 * The token stream does not depend on how the input is chunked, with or without the flag.
 *
 * ---- Schema mode (objects) ---------------------------------------------------------------------------------
 * Right after jpull_next returned JP_BEGIN_OBJ, the caller may declare that object's key set with jpull_schema.
 * From then until that object's JP_END_OBJ, every key of THAT object (direct members only) is compared by its
 * decoded bytes against the declared keys: an undeclared key gives JP_ERROR JPULL_E_KEY (no KEY token), a key
 * seen a second time gives JP_ERROR JPULL_E_SYNTAX, both with the offset of the key's opening quote, both
 * reported when the key is complete (before the colon is examined). Nested objects and arrays are not covered
 * unless the caller declares a schema when their own JP_BEGIN_OBJ is returned; a schema ends at its END_OBJ, so
 * an object that is a later sibling needs its own declaration. A key's limit/NOMEM error comes first. Without a
 * schema nothing is checked: {"a":1,"a":2} is accepted (the one deviation from jdom, see Grammar). */
#ifndef LIB_FMT_JPULL_JPULL_H
#define LIB_FMT_JPULL_JPULL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/base/core/str.h"

#define JPULL_MAX_DEPTH 64u          /* the DEFAULT max_depth (jpull_limits_default); equals JSON_MAX_DEPTH */
#define JPULL_DEPTH_CAP 128u         /* the largest max_depth jpull_init accepts (129 is refused) */
#define JPULL_SCHEMA_MAX_KEYS 32u    /* keys per declared object */
#define JPULL_SCHEMA_NEST 4u         /* schema'd objects open at once (nested declarations) */

typedef enum {
    JPULL_OK = 0,
    JPULL_E_SYNTAX,
    JPULL_E_DEPTH,
    JPULL_E_LIMIT,
    JPULL_E_NOMEM,
    JPULL_E_UTF8,
    JPULL_E_NUMBER,
    JPULL_E_ARG,
    JPULL_E_KEY /* 8: schema mode only */
} jpull_err_t;

typedef enum {
    JP_BEGIN_OBJ,
    JP_END_OBJ,
    JP_BEGIN_ARR,
    JP_END_ARR,
    JP_KEY,
    JP_STRING,
    JP_NUMBER,
    JP_TRUE,
    JP_FALSE,
    JP_NULL,
    JP_END,
    JP_NEED_MORE,
    JP_ERROR
} jpull_kind_t;

typedef struct {
    jpull_kind_t kind;
    core_str_t text;   /* KEY, STRING, NUMBER only; else len 0 */
    uint64_t offset;   /* see Tokens */
    jpull_err_t err;   /* JPULL_OK unless kind == JP_ERROR */
    bool overlong;     /* skip_overlong only (see Limits): a KEY, STRING or NUMBER validated but not stored; else false */
} jpull_tok_t;

typedef struct {
    size_t max_depth;
    size_t max_string;
    bool skip_overlong; /* see Limits */
} jpull_limits_t;

/* {JPULL_MAX_DEPTH, SIZE_MAX, false}. */
jpull_limits_t jpull_limits_default(void);

/* Inline state: caller declares it, never touches the fields, never copies it while a parse is in progress. 240 bytes
 * (at most 256). */
typedef struct {
    uint64_t priv_[30];
} jpull_t;

typedef struct {
    const core_str_t *keys; /* nkeys declared keys (decoded bytes); must outlive the object */
    size_t nkeys;           /* 0..JPULL_SCHEMA_MAX_KEYS */
} jpull_schema_t;

bool jpull_init(jpull_t *p, void *scratch, size_t scratch_cap, const jpull_limits_t *lim);
bool jpull_feed(jpull_t *p, core_str_t chunk, bool last);
jpull_kind_t jpull_next(jpull_t *p, jpull_tok_t *t);

/* Declare the key set of the object whose JP_BEGIN_OBJ the immediately preceding jpull_next returned (no other
 * jpull_ call in between except jpull_schema's own failed attempts). Returns false, changing nothing, for NULL p
 * or s, keys NULL with nkeys > 0, nkeys > JPULL_SCHEMA_MAX_KEYS, a previous token that was not JP_BEGIN_OBJ, a
 * second declaration for the same object, JPULL_SCHEMA_NEST schema'd objects already open, or (limits.skip_overlong)
 * a declared key longer than scratch_cap. */
bool jpull_schema(jpull_t *p, const jpull_schema_t *s);

#endif
