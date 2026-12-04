#include "util/base64.h"

static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t base64_encode(const uint8_t* in, size_t len, char* out) {
    size_t o = 0;

    for (size_t i = 0; i < len; i += 3) {
        size_t left = len - i;
        uint32_t group = (uint32_t)in[i] << 16;
        if (left > 1) group |= (uint32_t)in[i + 1] << 8;
        if (left > 2) group |= in[i + 2];

        out[o++] = ALPHABET[(group >> 18) & 0x3F];
        out[o++] = ALPHABET[(group >> 12) & 0x3F];
        out[o++] = left > 1 ? ALPHABET[(group >> 6) & 0x3F] : '=';
        out[o++] = left > 2 ? ALPHABET[group & 0x3F] : '=';
    }

    out[o] = '\0';
    return o;
}

static int value_of(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int base64_decode(const char* in, size_t len, uint8_t* out, size_t out_size) {
    if (len % 4 != 0) return -1;
    size_t o = 0;

    for (size_t i = 0; i < len; i += 4) {
        // Read the whole group first: out may be the buffer that in points into.
        char c[4] = { in[i], in[i + 1], in[i + 2], in[i + 3] };
        int pad = 0;
        if (c[3] == '=') pad = c[2] == '=' ? 2 : 1;
        if (pad > 0 && i + 4 != len) return -1;

        uint32_t group = 0;
        for (int k = 0; k < 4; k++) {
            int v = k >= 4 - pad ? 0 : value_of(c[k]);
            if (v < 0) return -1;
            group = (group << 6) | (uint32_t)v;
        }

        size_t bytes = 3 - (size_t)pad;
        if (o + bytes > out_size) return -1;
        out[o++] = (uint8_t)(group >> 16);
        if (bytes > 1) out[o++] = (uint8_t)(group >> 8);
        if (bytes > 2) out[o++] = (uint8_t)group;
    }

    return (int)o;
}
