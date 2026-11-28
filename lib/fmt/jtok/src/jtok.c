#include "lib/fmt/jtok/jtok.h"

jtok_kind_t jtok_kind(unsigned char c) {
    switch (c) {
    case '{': return JTOK_OBJECT;
    case '[': return JTOK_ARRAY;
    case '"': return JTOK_STRING;
    case 't':
    case 'f': return JTOK_BOOL;
    case 'n': return JTOK_NULL;
    case '-': return JTOK_NUMBER;
    default: return (c >= '0' && c <= '9') ? JTOK_NUMBER : JTOK_NONE;
    }
}

size_t jtok_skip_ws(const unsigned char *s, size_t n, size_t pos) {
    while (pos < n && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r')) {
        pos++;
    }
    return pos;
}

bool jtok_byte_is(const unsigned char *s, size_t n, size_t pos, unsigned char ch) { return pos < n && s[pos] == ch; }

bool jtok_literal(const unsigned char *s, size_t n, size_t pos, jtok_rest_t rest, jtok_lit_result_t *res) {
    size_t k;
    for (k = 0; k < rest.len; k++) {
        if (pos + k >= n) {
            res->err = n;
            return false;
        }
        if (s[pos + k] != (unsigned char)rest.text[k]) {
            res->err = pos + k;
            return false;
        }
    }
    res->end = pos + rest.len;
    return true;
}
