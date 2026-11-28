#include "lib/fmt/jutf8/jutf8.h"

#include <stdbool.h>

static bool cont(unsigned char c, unsigned char lo, unsigned char hi) { return c >= lo && c <= hi; }

/* Required length and the allowed range of the second byte for lead byte c; len 0 when c cannot lead. */
static size_t lead_info(unsigned char c, unsigned char *lo, unsigned char *hi) {
    *lo = 0x80;
    *hi = 0xBF;
    if (c < 0x80) {
        return 1;
    }
    if (c >= 0xC2 && c <= 0xDF) {
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        *lo = (c == 0xE0) ? 0xA0 : 0x80;
        *hi = (c == 0xED) ? 0x9F : 0xBF;
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        *lo = (c == 0xF0) ? 0x90 : 0x80;
        *hi = (c == 0xF4) ? 0x8F : 0xBF;
        return 4;
    }
    return 0;
}

size_t json_utf8_seq_len(const unsigned char *p, size_t n) {
    unsigned char lo, hi;
    size_t len, k;
    len = lead_info(p[0], &lo, &hi);
    if (len == 0 || len > n) {
        return 0;
    }
    if (len >= 2 && !cont(p[1], lo, hi)) {
        return 0;
    }
    for (k = 2; k < len; k++) {
        if (!cont(p[k], 0x80, 0xBF)) {
            return 0;
        }
    }
    return len;
}
