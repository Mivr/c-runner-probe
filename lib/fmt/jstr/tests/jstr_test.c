/* Tests for jstr/jstr.h: string scanning, escape and UTF-8 decoding, exact error offsets and the length limit.
 * Public header only. The same behaviour is exercised through the whole parser by lib/fmt/jdom/tests/{string,utf8}_test.c. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/fmt/jstr/jstr.h"

#define MARK ((size_t)0x1234)
#define BIG ((size_t)1 << 20)

typedef struct {
    jstr_err_t e;
    size_t end, len, err;
} res_t;

/* The bytes right past the input: a decoder that reads past n would see them. The default is a closing quote and a
 * letter; err_case also runs with hex digits after a `u` (an escape that runs into the end would complete) and with
 * UTF-8 continuation bytes (a truncated sequence would complete). */
static const char *g_tail = "\"x\0\0\0\0\0\0";
static const char *const g_tails[] = {"\"x\0\0\0\0\0\0", "11111111", "u1111111", "\x80\x80\x80\x80\x80\x80\x80\x80"};

/* Decodes the string whose opening quote is in[start]. The outputs are preset to MARK. */
static res_t decode_at(const char *in, size_t n, size_t start, size_t max, char *dst) {
    static unsigned char buf[600];
    res_t r = {JSTR_OK, MARK, MARK, MARK};
    memcpy(buf, in, n);
    memcpy(buf + n, g_tail, 8);
    jstr_span_t span = {buf, n};
    jstr_result_t out = {MARK, MARK, MARK};
    r.e = jstr_decode(span, start, max, dst, &out);
    r.end = out.end;
    r.len = out.out_len;
    r.err = out.err;
    return r;
}

static void expect_err(ctest_t *t, res_t r, jstr_err_t e, size_t at) {
    CHECK_EQ_I64(t, r.e, e);
    CHECK_EQ_U64(t, r.err, at);
    CHECK_EQ_U64(t, r.end, MARK);
    CHECK_EQ_U64(t, r.len, MARK);
}

/* tmpl is a string starting at its first byte (the quote) with a '^' where the error offset is expected. */
static void err_case(ctest_t *t, const char *tmpl, jstr_err_t code) {
    static char buf[256], out[256];
    size_t at = SIZE_MAX, i, o = 0;
    for (i = 0; tmpl[i] != '\0'; i++) {
        if (tmpl[i] == '^' && at == SIZE_MAX) {
            at = o;
        } else {
            buf[o++] = tmpl[i];
        }
    }
    CHECK(t, at != SIZE_MAX);
    for (i = 0; i < sizeof g_tails / sizeof g_tails[0]; i++) {
        g_tail = g_tails[i];
        expect_err(t, decode_at(buf, o, 0, BIG, NULL), code, at);
        expect_err(t, decode_at(buf, o, 0, BIG, out), code, at);
    }
    g_tail = g_tails[0];
}

typedef struct {
    const char *in;
    size_t in_len;
    const char *want;
    size_t want_len;
} str_case_t;

#define E(in, want) {(in), sizeof(in) - 1, (want), sizeof(want) - 1}

/* Counting pass, then the writing pass into an exactly sized buffer with canaries on both sides. */
static void check_ok(ctest_t *t, const str_case_t *c) {
    static char area[600];
    res_t r = decode_at(c->in, c->in_len, 0, BIG, NULL);
    CHECK_EQ_I64(t, r.e, JSTR_OK);
    CHECK_EQ_U64(t, r.end, c->in_len);
    CHECK_EQ_U64(t, r.len, c->want_len);
    CHECK_EQ_U64(t, r.err, MARK);
    memset(area, 0x5a, sizeof area);
    r = decode_at(c->in, c->in_len, 0, BIG, area + 8);
    CHECK_EQ_I64(t, r.e, JSTR_OK);
    CHECK_EQ_U64(t, r.end, c->in_len);
    CHECK_EQ_U64(t, r.len, c->want_len);
    if (r.len == c->want_len) {
        CHECK_EQ_MEM(t, area + 8, c->want_len, c->want, c->want_len);
        CHECK_EQ_U64(t, (unsigned char)area[7], 0x5a);
        CHECK_EQ_U64(t, (unsigned char)area[8 + c->want_len], 0x5a);
    }
    /* the limit is exactly the decoded length */
    r = decode_at(c->in, c->in_len, 0, c->want_len, NULL);
    CHECK_EQ_I64(t, r.e, JSTR_OK);
    if (c->want_len > 0) {
        expect_err(t, decode_at(c->in, c->in_len, 0, c->want_len - 1, NULL), JSTR_E_LIMIT, 0);
    }
}

static void run_cases(ctest_t *t, const str_case_t *cases, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        check_ok(t, &cases[i]);
    }
}

static void t_plain_strings(ctest_t *t) {
    static const str_case_t c[] = {
        E("\"\"", ""), E("\"a\"", "a"), E("\"abc\"", "abc"), E("\"hello world\"", "hello world"), E("\" \"", " "),
        E("\"/\"", "/"), E("\"{}[]:,\"", "{}[]:,"), E("\"\x7f\"", "\x7f"),
    };
    run_cases(t, c, sizeof c / sizeof c[0]);
}

static void t_simple_escapes(ctest_t *t) {
    static const str_case_t c[] = {
        E("\"\\\"\"", "\""), E("\"\\\\\"", "\\"), E("\"\\/\"", "/"), E("\"\\b\"", "\b"), E("\"\\f\"", "\f"),
        E("\"\\n\"", "\n"), E("\"\\r\"", "\r"), E("\"\\t\"", "\t"), E("\"a\\nb\"", "a\nb"), E("\"\\n\\n\"", "\n\n"),
        E("\"\\\\n\"", "\\n"), E("\"\\\\\\\"\"", "\\\""), E("\"x\\\"y\\\\z\\/w\"", "x\"y\\z/w"),
    };
    run_cases(t, c, sizeof c / sizeof c[0]);
}

static void t_unicode_escapes_by_encoded_length(ctest_t *t) {
    static const str_case_t c[] = {
        E("\"\\u0041\"", "A"), E("\"\\u0000\"", "\0"), E("\"\\u001f\"", "\x1f"), E("\"\\u0022\"", "\""),
        E("\"\\u005c\"", "\\"), E("\"\\u005C\"", "\\"), E("\"\\u007f\"", "\x7f"), E("\"\\u0080\"", "\xc2\x80"),
        E("\"\\u00e9\"", "\xc3\xa9"), E("\"\\u00E9\"", "\xc3\xa9"), E("\"\\u00ff\"", "\xc3\xbf"),
        E("\"\\u0100\"", "\xc4\x80"), E("\"\\u07ff\"", "\xdf\xbf"), E("\"\\u0800\"", "\xe0\xa0\x80"),
        E("\"\\u12aB\"", "\xe1\x8a\xab"), E("\"\\u20ac\"", "\xe2\x82\xac"), E("\"\\ud000\"", "\xed\x80\x80"),
        E("\"\\ud7ff\"", "\xed\x9f\xbf"), E("\"\\uD7FF\"", "\xed\x9f\xbf"), E("\"\\ue000\"", "\xee\x80\x80"),
        E("\"\\uE000\"", "\xee\x80\x80"), E("\"\\ufffd\"", "\xef\xbf\xbd"), E("\"\\uffff\"", "\xef\xbf\xbf"),
        E("\"\\uFFFF\"", "\xef\xbf\xbf"), E("\"a\\u00e9b\"", "a\xc3\xa9" "b"), E("\"\\u0041\\u0042\"", "AB"),
        E("\"\\u0000\\u0000\"", "\0\0"), E("\"a\\u0000b\"", "a\0b"),
    };
    run_cases(t, c, sizeof c / sizeof c[0]);
}

static void t_surrogate_pairs(ctest_t *t) {
    static const str_case_t c[] = {
        E("\"\\ud800\\udc00\"", "\xf0\x90\x80\x80"), E("\"\\ud800\\udfff\"", "\xf0\x90\x8f\xbf"),
        E("\"\\udbff\\udc00\"", "\xf4\x8f\xb0\x80"), E("\"\\udbff\\udfff\"", "\xf4\x8f\xbf\xbf"),
        E("\"\\ud83d\\ude00\"", "\xf0\x9f\x98\x80"), E("\"\\uD83D\\uDE00\"", "\xf0\x9f\x98\x80"),
        E("\"\\uD834\\uDD1E\"", "\xf0\x9d\x84\x9e"), E("\"a\\ud83d\\ude00b\"", "a\xf0\x9f\x98\x80" "b"),
        E("\"\\ud83d\\ude00\\ud83d\\ude00\"", "\xf0\x9f\x98\x80\xf0\x9f\x98\x80"),
        E("\"\\ud800\\udc00\\u0041\"", "\xf0\x90\x80\x80" "A"),
    };
    run_cases(t, c, sizeof c / sizeof c[0]);
}

static void t_raw_utf8_passthrough(ctest_t *t) {
    static const str_case_t c[] = {
        E("\"\xc2\x80\"", "\xc2\x80"), E("\"\xc3\xa9\"", "\xc3\xa9"), E("\"\xdf\xbf\"", "\xdf\xbf"),
        E("\"\xe0\xa0\x80\"", "\xe0\xa0\x80"), E("\"\xe2\x82\xac\"", "\xe2\x82\xac"), E("\"\xed\x9f\xbf\"", "\xed\x9f\xbf"),
        E("\"\xee\x80\x80\"", "\xee\x80\x80"), E("\"\xef\xbf\xbf\"", "\xef\xbf\xbf"),
        E("\"\xf0\x90\x80\x80\"", "\xf0\x90\x80\x80"), E("\"\xf0\x9f\x98\x80\"", "\xf0\x9f\x98\x80"),
        E("\"\xf4\x8f\xbf\xbf\"", "\xf4\x8f\xbf\xbf"), E("\"a\xc3\xa9" "b\xf0\x9f\x98\x80" "c\"", "a\xc3\xa9" "b\xf0\x9f\x98\x80" "c"),
    };
    run_cases(t, c, sizeof c / sizeof c[0]);
}

static void t_hex_digit_positions(ctest_t *t) {
    static const char hexd[] = "0123456789abcdefABCDEF";
    size_t i;
    for (i = 0; i < sizeof hexd - 1; i++) {
        unsigned nib = (unsigned)(i < 16 ? i : i - 6);
        char in[16], out[8];
        res_t r;
        int n = snprintf(in, sizeof in, "\"\\u000%c\"", hexd[i]);
        r = decode_at(in, (size_t)n, 0, BIG, out);
        CHECK(t, r.e == JSTR_OK && r.len == 1 && (unsigned char)out[0] == nib);
        n = snprintf(in, sizeof in, "\"\\u00%c0\"", hexd[i]);
        r = decode_at(in, (size_t)n, 0, BIG, out);
        CHECK(t, r.e == JSTR_OK);
        if (nib < 8) {
            CHECK(t, r.len == 1 && (unsigned char)out[0] == nib * 16u);
        } else {
            CHECK(t, r.len == 2 && (unsigned char)out[0] == (0xC0u | ((nib * 16u) >> 6)));
            CHECK(t, r.len == 2 && (unsigned char)out[1] == (0x80u | ((nib * 16u) & 0x3fu)));
        }
        n = snprintf(in, sizeof in, "\"\\u0%c00\"", hexd[i]);
        r = decode_at(in, (size_t)n, 0, BIG, out);
        CHECK(t, r.e == JSTR_OK);
        if (nib == 0) {
            CHECK(t, r.len == 1 && out[0] == 0);
        } else if (nib < 8) {
            CHECK(t, r.len == 2 && (unsigned char)out[0] == (0xC0u | (nib << 2)) && out[1] == (char)0x80);
        } else {
            CHECK(t, r.len == 3);
        }
        if (hexd[i] != 'd' && hexd[i] != 'D') {
            n = snprintf(in, sizeof in, "\"\\u%c000\"", hexd[i]);
            r = decode_at(in, (size_t)n, 0, BIG, out);
            CHECK(t, r.e == JSTR_OK);
            CHECK(t, nib == 0 ? (r.len == 1 && out[0] == 0) : (r.len == 3 && (unsigned char)out[0] == (0xE0u | nib)));
        }
    }
}

static void t_start_offset_and_end(ctest_t *t) {
    static const char in[] = "[1,\"a\\u00e9b\", 2]";
    char out[8];
    res_t r = decode_at(in, sizeof in - 1, 3, BIG, out);
    CHECK_EQ_I64(t, r.e, JSTR_OK);
    CHECK_EQ_U64(t, r.end, 13);
    CHECK_EQ_U64(t, r.len, 4);
    CHECK_EQ_MEM(t, out, 4, "a\xc3\xa9" "b", 4);
    /* an error offset is absolute, not relative to the start */
    expect_err(t, decode_at("[1,\"ab\xff\"", 9, 3, BIG, NULL), JSTR_E_UTF8, 6);
    expect_err(t, decode_at("[1,\"ab", 6, 3, BIG, NULL), JSTR_E_SYNTAX, 6);
    expect_err(t, decode_at("[1,\"abcd\"", 9, 3, 3, NULL), JSTR_E_LIMIT, 3);
}

static void t_length_limit(ctest_t *t) {
    res_t r = decode_at("\"\"", 2, 0, 0, NULL);
    CHECK_EQ_I64(t, r.e, JSTR_OK);
    CHECK_EQ_U64(t, r.len, 0);
    expect_err(t, decode_at("\"a\"", 3, 0, 0, NULL), JSTR_E_LIMIT, 0);
    /* escapes count as the bytes they decode to */
    CHECK_EQ_I64(t, decode_at("\"\\u00e9\"", 8, 0, 2, NULL).e, JSTR_OK);
    expect_err(t, decode_at("\"\\u00e9\"", 8, 0, 1, NULL), JSTR_E_LIMIT, 0);
    CHECK_EQ_I64(t, decode_at("\"\\ud83d\\ude00\"", 14, 0, 4, NULL).e, JSTR_OK);
    expect_err(t, decode_at("\"\\ud83d\\ude00\"", 14, 0, 3, NULL), JSTR_E_LIMIT, 0);
    /* the limit fires as soon as it is passed: before a later error, but after an earlier one */
    expect_err(t, decode_at("\"abcd\xff\"", 7, 0, 2, NULL), JSTR_E_LIMIT, 0);
    expect_err(t, decode_at("\"ab\xff" "cd\"", 7, 0, 2, NULL), JSTR_E_UTF8, 3);
    expect_err(t, decode_at("\"abcd", 5, 0, 3, NULL), JSTR_E_LIMIT, 0);
    expect_err(t, decode_at("\"abc", 4, 0, 3, NULL), JSTR_E_SYNTAX, 4);
}

static void t_invalid_utf8_in_strings(ctest_t *t) {
    static const char *const bad[] = {
        "\"^\xc0\x80\"", "\"^\xc1\xbf\"", "\"^\xe0\x80\x80\"", "\"^\xe0\x9f\xbf\"", "\"^\xf0\x80\x80\x80\"",
        "\"^\xf0\x8f\xbf\xbf\"", "\"^\xed\xa0\x80\"", "\"^\xed\xbf\xbf\"", "\"^\xed\xa0\x80\xed\xb0\x80\"",
        "\"^\xf4\x90\x80\x80\"", "\"^\xf5\x80\x80\x80\"", "\"^\xf8\x88\x80\x80\x80\"", "\"^\xff\"", "\"^\xfe\"",
        "\"^\x80\"", "\"^\xbf\"", "\"^\xc3\"", "\"^\xe2\x82\"", "\"^\xf0\x9f\x98\"",
        "\"^\xc3\x41\"", "\"^\xe2\x82\x41\"", "\"^\xe2\x41\x82\"", "\"^\xf0\x9f\x41\x80\"", "\"^\xf0\x41\x80\x80\"",
        "\"^\xc3\xc3\xa9\"", "\"^\xe2\x82\xe2\x82\xac\"", "\"ab^\xc3\"", "\"ab^\xff\"", "\"\xc3\xa9^\xa9\"",
        "\"\xc3\xa9\xc3\xa9^\x80\"", "\"a\\n^\xc0\"", "\"\\u00e9^\xc0\"",
        /* truncated at the end of the input */
        "\"^\xc3", "\"x^\xe2\x82", "\"^\xf0\x9f\x98",
    };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_case(t, bad[i], JSTR_E_UTF8);
    }
}

static void t_every_continuation_or_invalid_lead_byte(ctest_t *t) {
    int b;
    for (b = 0x80; b <= 0xff; b++) {
        char in[3] = {'"', (char)b, '"'};
        expect_err(t, decode_at(in, 3, 0, BIG, NULL), JSTR_E_UTF8, 1);
    }
}

/* `"` lead b tail... `"`: valid exactly when b is in [lo, hi]; invalid is JSTR_E_UTF8 at the lead (offset 1). */
static void second_byte_case(ctest_t *t, unsigned lead, unsigned lo, unsigned hi, size_t cont) {
    unsigned b;
    for (b = 0; b <= 0xff; b++) {
        char in[8];
        size_t n = 0, k;
        res_t r;
        in[n++] = '"';
        in[n++] = (char)lead;
        in[n++] = (char)b;
        for (k = 0; k < cont; k++) {
            in[n++] = (char)0x80;
        }
        in[n++] = '"';
        r = decode_at(in, n, 0, BIG, NULL);
        if (b >= lo && b <= hi) {
            CHECK_EQ_I64(t, r.e, JSTR_OK);
            CHECK_EQ_U64(t, r.end, n);
        } else {
            expect_err(t, r, JSTR_E_UTF8, 1);
        }
    }
}

static void t_second_byte_ranges(ctest_t *t) {
    second_byte_case(t, 0xc2, 0x80, 0xbf, 0);
    second_byte_case(t, 0xdf, 0x80, 0xbf, 0);
    second_byte_case(t, 0xe0, 0xa0, 0xbf, 1);
    second_byte_case(t, 0xe1, 0x80, 0xbf, 1);
    second_byte_case(t, 0xed, 0x80, 0x9f, 1);
    second_byte_case(t, 0xef, 0x80, 0xbf, 1);
    second_byte_case(t, 0xf0, 0x90, 0xbf, 2);
    second_byte_case(t, 0xf1, 0x80, 0xbf, 2);
    second_byte_case(t, 0xf4, 0x80, 0x8f, 2);
}

static void t_lone_surrogate_escapes(ctest_t *t) {
    static const char *const bad[] = {
        "\"^\\ud800\"", "\"^\\udbff\"", "\"^\\udc00\"", "\"^\\udfff\"", "\"^\\uD800\"", "\"^\\uDFFF\"",
        "\"a^\\ud800b\"", "\"a^\\udc00b\"", "\"^\\ud800abc\"", "\"^\\ud800\\ud800\"", "\"^\\ud800\\udbff\"",
        "\"^\\ud800\\u0041\"", "\"^\\ud800\\ue000\"", "\"^\\ud800\\ud7ff\"", "\"^\\udbff\\u0000\"",
        "\"^\\ud800\\n\"", "\"^\\ud800\\\\\"", "\"^\\ud800\\\"\"", "\"^\\udc00\\ud800\"", "\"^\\udc00\\udc00\"",
        "\"^\\udfff\\udfff\"", "\"\\ud83d\\ude00^\\ud83d\"", "\"\\ud83d\\ude00^\\ude00\"", "\"\\u0041^\\udc00\"",
        "\"^\\ud800\\\\ude00\"", "\"^\\ud800xxdc00\"", "\"^\\ud800\\xdc00\"", "\"^\\ud800xudc00\"", "\"^\\ud800\\u\"", "\"^\\ud800\\udc0\"", "\"^\\ud800\\udc0g\"", "\"^\\ud800\\", "\"^\\ud800\\u",
        "\"^\\ud800\\udc",
    };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_case(t, bad[i], JSTR_E_UTF8);
    }
}

static int is_escape_letter(int b) {
    return b == '"' || b == '\\' || b == '/' || b == 'b' || b == 'f' || b == 'n' || b == 'r' || b == 't';
}

static void t_bad_escape_letters(ctest_t *t) {
    static const char *const bad[] = {
        "\"\\^x\"", "\"\\^a\"", "\"\\^U0041\"", "\"\\^'\"", "\"\\^0\"", "\"\\^ \"", "\"\\^B\"", "\"\\^N\"", "\"\\^v\"",
        "\"\\^e\"", "\"\\^z\"", "\"\\^<\"", "\"a\\^qb\"", "\"\\n\\^q\"", "\"\\^\x7f\"", "\"\\^\xc3\xa9\"",
    };
    size_t i;
    int b;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_case(t, bad[i], JSTR_E_SYNTAX);
    }
    for (b = 0x20; b < 0x7f; b++) {
        char in[4] = {'"', '\\', (char)b, '"'};
        res_t r = decode_at(in, 4, 0, BIG, NULL);
        if (is_escape_letter(b)) {
            CHECK_EQ_I64(t, r.e, JSTR_OK);
            CHECK_EQ_U64(t, r.len, 1);
        } else {
            expect_err(t, r, JSTR_E_SYNTAX, b == 'u' ? 3u : 2u);
        }
    }
}

static void t_bad_unicode_escape_digits(ctest_t *t) {
    static const char bad[] = "gG/:@`xz -+.\"\\";
    size_t i, pos;
    for (pos = 0; pos < 4; pos++) {
        for (i = 0; i < sizeof bad - 1; i++) {
            char in[16];
            size_t n = 0, k;
            in[n++] = '"';
            in[n++] = '\\';
            in[n++] = 'u';
            for (k = 0; k < 4; k++) {
                in[n++] = (k == pos) ? bad[i] : '1';
            }
            in[n++] = '"';
            in[n++] = ' ';
            expect_err(t, decode_at(in, n, 0, BIG, NULL), JSTR_E_SYNTAX, 3 + pos);
        }
    }
}

static void t_truncated_and_unterminated(ctest_t *t) {
    static const char *const bad[] = {
        "\"\\u^\"", "\"\\u1^\"", "\"\\u12^\"", "\"\\u123^\"", "\"\\u^", "\"\\u12^", "\"\\u123^", "\"\\^", "\"\\\"^",
        "\"abc\\u00e^", "\"^", "\"abc^", "\"abc\\\\^",
    };
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_case(t, bad[i], JSTR_E_SYNTAX);
    }
}

static void t_raw_control_bytes_rejected(ctest_t *t) {
    int b;
    for (b = 0; b < 0x20; b++) {
        char in[5] = {'"', 'a', (char)b, 'b', '"'};
        expect_err(t, decode_at(in, 5, 0, BIG, NULL), JSTR_E_SYNTAX, 2);
    }
    CHECK_EQ_I64(t, decode_at("\"a b\"", 5, 0, BIG, NULL).e, JSTR_OK);
    CHECK_EQ_I64(t, decode_at("\"a\x7f" "b\"", 5, 0, BIG, NULL).e, JSTR_OK);
}

CTEST_SUITE("jstr",
    {"plain_strings", t_plain_strings},
    {"simple_escapes", t_simple_escapes},
    {"unicode_escapes_by_encoded_length", t_unicode_escapes_by_encoded_length},
    {"surrogate_pairs", t_surrogate_pairs},
    {"raw_utf8_passthrough", t_raw_utf8_passthrough},
    {"hex_digit_positions", t_hex_digit_positions},
    {"start_offset_and_end", t_start_offset_and_end},
    {"length_limit", t_length_limit},
    {"invalid_utf8_in_strings", t_invalid_utf8_in_strings},
    {"every_continuation_or_invalid_lead_byte", t_every_continuation_or_invalid_lead_byte},
    {"second_byte_ranges", t_second_byte_ranges},
    {"lone_surrogate_escapes", t_lone_surrogate_escapes},
    {"bad_escape_letters", t_bad_escape_letters},
    {"bad_unicode_escape_digits", t_bad_unicode_escape_digits},
    {"truncated_and_unterminated", t_truncated_and_unterminated},
    {"raw_control_bytes_rejected", t_raw_control_bytes_rejected})
