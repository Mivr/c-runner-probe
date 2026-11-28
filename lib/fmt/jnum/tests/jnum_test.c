/* Tests for jnum/jnum.h: number scanning (end and error offsets) and checked integer conversion.
 * Public header only. The same cases are exercised through the whole parser by lib/fmt/jdom/tests/number_test.c. */
#include <stdint.h>
#include <string.h>

#include "ctest/ctest.h"
#include "lib/base/core/str.h"
#include "lib/fmt/jnum/jnum.h"

#define MARK_END ((size_t)0x1234)
#define MARK_I (INT64_C(0x1234567890ab))
#define MARK_U (UINT64_C(0xfedcba9876543210))

/* Scans text[start..n) (the buffer is longer than n by the caller's design: bytes past n must not be read). */
static bool scan(const char *text, size_t n, size_t start, size_t *end, size_t *err) {
    return jnum_scan((const unsigned char *)text, n, start, end, err);
}

/* Scans `num` followed by bytes that would continue a number if they were in range; expects success ending at
 * len(num), also with one non-continuing byte in range and behind an offset. */
static void ok_scan(ctest_t *t, const char *num) {
    char buf[96];
    size_t n = strlen(num), end = MARK_END, err = MARK_END;
    memcpy(buf, num, n);
    memcpy(buf + n, "9.5e+3", 7);
    CHECK(t, scan(buf, n, 0, &end, &err));
    CHECK_EQ_U64(t, end, n);
    CHECK_EQ_U64(t, err, MARK_END);
    /* followed by a byte that cannot continue it, in range: the same end */
    buf[n] = 'x';
    end = MARK_END;
    CHECK(t, scan(buf, n + 1, 0, &end, &err));
    CHECK_EQ_U64(t, end, n);
    /* behind an offset */
    memmove(buf + 3, buf, n + 1);
    memcpy(buf, "ab,", 3);
    end = MARK_END;
    CHECK(t, scan(buf, n + 4, 3, &end, &err));
    CHECK_EQ_U64(t, end, n + 3);
}

static void t_scan_valid(ctest_t *t) {
    static const char *const good[] = {
        "0", "1", "9", "10", "123", "-0", "-1", "-10", "0.0", "0.5", "-0.5", "10.25", "1.000000", "0e0", "0E0", "1e0",
        "1E2", "1e+2", "1e-2", "1E+2", "1E-2", "-0e0", "1.5e3", "1.5E-3", "0.0e0", "-1e-0", "123.456e789",
        "1e999999999999", "5e00", "0.000001", "-123.0e+0", "9223372036854775808", "1.0",
    };
    size_t i;
    for (i = 0; i < sizeof good / sizeof good[0]; i++) {
        ok_scan(t, good[i]);
    }
}

/* tmpl holds the number with a '^' at the offset the error is expected at; true: scan fails there. */
static void err_scan(ctest_t *t, const char *tmpl) {
    char buf[96];
    size_t at = SIZE_MAX, i, o = 0, end = MARK_END, err = MARK_END;
    for (i = 0; tmpl[i] != '\0'; i++) {
        if (tmpl[i] == '^' && at == SIZE_MAX) {
            at = o;
        } else {
            buf[o++] = tmpl[i];
        }
    }
    memcpy(buf + o, "99", 3); /* digits right past the end must not be read */
    CHECK(t, at != SIZE_MAX);
    CHECK(t, !scan(buf, o, 0, &end, &err));
    CHECK_EQ_U64(t, err, at);
    CHECK_EQ_U64(t, end, MARK_END);
}

static void t_minus_needs_a_digit(ctest_t *t) {
    static const char *const bad[] = {"-^", "-^x", "-^ 1", "-^-1", "-^+1", "-^.5", "-^e5", "-^]", "-^\n1"};
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_scan(t, bad[i]);
    }
}

static void t_leading_zero_then_digit(ctest_t *t) {
    static const char *const bad[] = {"0^0", "0^1", "0^9", "0^01", "0^0.5", "-0^0", "-0^1", "-0^9", "0^1.5", "-0^1e5"};
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_scan(t, bad[i]);
    }
}

static void t_fraction_needs_a_digit(ctest_t *t) {
    static const char *const bad[] = {"1.^", "1.^x", "1.^e5", "1.^E5", "0.^", "-1.^", "-0.^", "1.^ ", "1.^.5", "1.^-",
                                      "1.^+1", "12345.^"};
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_scan(t, bad[i]);
    }
}

static void t_exponent_needs_a_digit(ctest_t *t) {
    static const char *const bad[] = {"1e^", "1E^", "1e+^", "1e-^", "1E+^", "1E-^", "1e^x", "1e+^x", "1e-^x", "1e^.",
                                      "1e+^+", "1e+^-", "1e-^+", "1e^ ", "1e-^-", "1.5e^", "1.5E+^", "0e^", "-0e^",
                                      "-1e+^", "1e^e5", "1e+^e5"};
    size_t i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        err_scan(t, bad[i]);
    }
}

/* A number ends where the next byte cannot continue it: no error, the end is just before that byte. */
static void t_stops_before_non_continuation(ctest_t *t) {
    static const struct {
        const char *text;
        size_t end;
    } c[] = {{"1x", 1}, {"0x10", 1}, {"1.5.2", 3}, {"1e5e", 3}, {"1e5.5", 3}, {"1_000", 1}, {"1+1", 1}, {"1-1", 1},
             {"-1-1", 2}, {"1,", 1}, {"1 2", 1}, {"1]", 1}, {"1}", 1}, {"1:", 1}, {"0.5.", 3}, {"123abc", 3}, {"-5f", 2},
             {"1E5E", 3}, {"0.5e1.", 5}};
    size_t i, end, err = MARK_END;
    for (i = 0; i < sizeof c / sizeof c[0]; i++) {
        end = MARK_END;
        CHECK(t, scan(c[i].text, strlen(c[i].text), 0, &end, &err));
        CHECK_EQ_U64(t, end, c[i].end);
    }
    CHECK_EQ_U64(t, err, MARK_END);
}

/* The input ends inside a number: bytes past n are never read, whatever they are. */
static void t_end_of_input_cuts_the_number(ctest_t *t) {
    static const char buf[] = "12.5e+12 345";
    /* n: 1 "1", 2 "12", 3 "12." (error at 3), 4 "12.5", 5 "12.5e" (5), 6 "12.5e+" (6), 7 "12.5e+1", 8 "12.5e+12" */
    static const bool good[] = {true, true, false, true, false, false, true, true};
    size_t n, end, err;
    for (n = 1; n <= 8; n++) {
        end = MARK_END;
        err = MARK_END;
        CHECK(t, scan(buf, n, 0, &end, &err) == good[n - 1]);
        CHECK_EQ_U64(t, good[n - 1] ? end : err, n);
        CHECK_EQ_U64(t, good[n - 1] ? err : end, MARK_END);
    }
    end = MARK_END;
    CHECK(t, !scan("-1", 1, 0, &end, &err));
    CHECK_EQ_U64(t, err, 1);
    CHECK(t, scan("0", 1, 0, &end, &err));
    CHECK_EQ_U64(t, end, 1);
    CHECK(t, !scan("-0", 1, 0, &end, &err));
    CHECK_EQ_U64(t, err, 1);
}

typedef struct {
    const char *text;
    int i_ok;
    int64_t i_val;
    int u_ok;
    uint64_t u_val;
} conv_case_t;

static void check_conv(ctest_t *t, const conv_case_t *c) {
    int64_t i = MARK_I;
    uint64_t u = MARK_U;
    core_str_t s = core_str_from_cstr(c->text);
    CHECK(t, jnum_to_i64(s, &i) == (c->i_ok != 0));
    CHECK_EQ_I64(t, i, c->i_ok ? c->i_val : MARK_I);
    CHECK(t, jnum_to_u64(s, &u) == (c->u_ok != 0));
    CHECK_EQ_U64(t, u, c->u_ok ? c->u_val : MARK_U);
}

static void run_conv(ctest_t *t, const conv_case_t *cases, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        check_conv(t, &cases[i]);
    }
}

static void t_small_integers(ctest_t *t) {
    static const conv_case_t c[] = {
        {"0", 1, 0, 1, 0}, {"1", 1, 1, 1, 1}, {"9", 1, 9, 1, 9}, {"10", 1, 10, 1, 10}, {"42", 1, 42, 1, 42},
        {"255", 1, 255, 1, 255}, {"65536", 1, 65536, 1, 65536},
        {"2147483647", 1, INT32_MAX, 1, INT32_MAX},
        {"2147483648", 1, INT64_C(2147483648), 1, UINT64_C(2147483648)},
        {"4294967296", 1, INT64_C(4294967296), 1, UINT64_C(4294967296)},
        {"1234567890123456789", 1, INT64_C(1234567890123456789), 1, UINT64_C(1234567890123456789)},
        {"-1", 1, -1, 0, 0}, {"-9", 1, -9, 0, 0}, {"-10", 1, -10, 0, 0}, {"-2147483648", 1, INT32_MIN, 0, 0},
        {"-2147483649", 1, INT64_C(-2147483649), 0, 0}, {"-0", 1, 0, 0, 0},
    };
    run_conv(t, c, sizeof c / sizeof c[0]);
}

static void t_integer_range_edges(ctest_t *t) {
    static const conv_case_t c[] = {
        {"9223372036854775806", 1, INT64_MAX - 1, 1, UINT64_C(9223372036854775806)},
        {"9223372036854775807", 1, INT64_MAX, 1, UINT64_C(9223372036854775807)},
        {"9223372036854775808", 0, 0, 1, UINT64_C(9223372036854775808)},
        {"9223372036854775809", 0, 0, 1, UINT64_C(9223372036854775809)},
        {"18446744073709551614", 0, 0, 1, UINT64_MAX - 1},
        {"18446744073709551615", 0, 0, 1, UINT64_MAX},
        {"18446744073709551616", 0, 0, 0, 0},
        {"99999999999999999999", 0, 0, 0, 0},
        {"-9223372036854775807", 1, -INT64_MAX, 0, 0},
        {"-9223372036854775808", 1, INT64_MIN, 0, 0},
        {"-9223372036854775809", 0, 0, 0, 0},
        {"-18446744073709551615", 0, 0, 0, 0},
        {"-99999999999999999999", 0, 0, 0, 0},
    };
    run_conv(t, c, sizeof c / sizeof c[0]);
}

static void t_non_integer_literals_do_not_convert(ctest_t *t) {
    static const conv_case_t c[] = {
        {"0.0", 0, 0, 0, 0}, {"-0.0", 0, 0, 0, 0}, {"1.5", 0, 0, 0, 0}, {"1e2", 0, 0, 0, 0}, {"1E2", 0, 0, 0, 0},
        {"1e+2", 0, 0, 0, 0}, {"1e-2", 0, 0, 0, 0}, {"0e0", 0, 0, 0, 0}, {"-0e0", 0, 0, 0, 0}, {"1.5e3", 0, 0, 0, 0},
        {"12345678901234567890.5", 0, 0, 0, 0}, {"-123.0e+0", 0, 0, 0, 0},
    };
    run_conv(t, c, sizeof c / sizeof c[0]);
}

static void t_conversion_uses_the_text_length(ctest_t *t) {
    /* the text is a slice: bytes after it are not part of the number */
    static const char buf[] = "12345";
    int64_t i = MARK_I;
    uint64_t u = MARK_U;
    CHECK(t, jnum_to_i64((core_str_t){buf, 3}, &i) && i == 123);
    CHECK(t, jnum_to_u64((core_str_t){buf, 1}, &u) && u == 1);
    CHECK(t, jnum_to_i64((core_str_t){"-12345", 3}, &i) && i == -12);
}

CTEST_SUITE("jnum",
    {"scan_valid", t_scan_valid},
    {"minus_needs_a_digit", t_minus_needs_a_digit},
    {"leading_zero_then_digit", t_leading_zero_then_digit},
    {"fraction_needs_a_digit", t_fraction_needs_a_digit},
    {"exponent_needs_a_digit", t_exponent_needs_a_digit},
    {"stops_before_non_continuation", t_stops_before_non_continuation},
    {"end_of_input_cuts_the_number", t_end_of_input_cuts_the_number},
    {"small_integers", t_small_integers},
    {"integer_range_edges", t_integer_range_edges},
    {"non_integer_literals_do_not_convert", t_non_integer_literals_do_not_convert},
    {"conversion_uses_the_text_length", t_conversion_uses_the_text_length})
