#include "lib/fmt/jnum/jnum.h"

#include "lib/base/core/parse.h"

static bool digit_at(const unsigned char *s, size_t n, size_t pos) { return pos < n && s[pos] >= '0' && s[pos] <= '9'; }

static size_t skip_digits(const unsigned char *s, size_t n, size_t pos) {
    while (digit_at(s, n, pos)) {
        pos++;
    }
    return pos;
}

/* Scans one number; see jnum.h. */
bool jnum_scan(const unsigned char *s, size_t n, size_t start, size_t *end, size_t *err) {
    size_t pos = start;
    if (s[pos] == '-') {
        pos++;
    }
    if (!digit_at(s, n, pos)) {
        *err = pos;
        return false;
    }
    if (s[pos] == '0') {
        pos++;
        if (digit_at(s, n, pos)) {
            *err = pos;
            return false;
        }
    } else {
        pos = skip_digits(s, n, pos);
    }
    if (pos < n && s[pos] == '.') {
        pos++;
        if (!digit_at(s, n, pos)) {
            *err = pos;
            return false;
        }
        pos = skip_digits(s, n, pos);
    }
    if (pos < n && (s[pos] == 'e' || s[pos] == 'E')) {
        pos++;
        if (pos < n && (s[pos] == '+' || s[pos] == '-')) {
            pos++;
        }
        if (!digit_at(s, n, pos)) {
            *err = pos;
            return false;
        }
        pos = skip_digits(s, n, pos);
    }
    *end = pos;
    return true;
}

/* Splits a number's text into its sign and the rest. The text comes from jnum_scan, so it is -?digits... and
 * never empty. core_parse_u64 then accepts only a pure digit string, which rejects a fraction or an exponent. */
static void split_sign(core_str_t t, bool *neg, core_str_t *digits) {
    *neg = t.ptr[0] == '-';
    digits->ptr = t.ptr + *neg;
    digits->len = t.len - *neg;
}

bool jnum_to_u64(core_str_t text, uint64_t *out) {
    core_str_t d;
    bool neg;
    uint64_t mag;
    split_sign(text, &neg, &d);
    if (neg || !core_parse_u64(d, &mag)) {
        return false;
    }
    *out = mag;
    return true;
}

bool jnum_to_i64(core_str_t text, int64_t *out) {
    core_str_t d;
    bool neg;
    uint64_t mag;
    split_sign(text, &neg, &d);
    if (!core_parse_u64(d, &mag)) {
        return false;
    }
    if (neg) {
        if (mag > (uint64_t)INT64_MAX + 1u) {
            return false;
        }
        *out = (int64_t)(0u - mag);
        return true;
    }
    if (mag > (uint64_t)INT64_MAX) {
        return false;
    }
    *out = (int64_t)mag;
    return true;
}
