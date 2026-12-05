#include "util/web_ui_http.h"
#include <stdio.h>
#include <string.h>

// The app descriptor keeps 31 characters of the version; nothing longer is ever compiled in.
#define ETAG_VERSION_MAX 31

bool web_ui_gzip_crc32(const uint8_t* data, size_t len, uint32_t* crc) {
    // A gzip member is at least a 10-byte header and an 8-byte trailer (CRC-32, then the size),
    // both little-endian. 08 is deflate, the only method there is.
    if (data == NULL || len < 18 || data[0] != 0x1f || data[1] != 0x8b || data[2] != 0x08) {
        return false;
    }
    const uint8_t* t = data + len - 8;
    *crc = (uint32_t)t[0] | (uint32_t)t[1] << 8 | (uint32_t)t[2] << 16 | (uint32_t)t[3] << 24;
    return true;
}

web_ui_route_t web_ui_route(bool is_get, bool is_websocket) {
    if (!is_get) return WEB_UI_ROUTE_FRAME;
    return is_websocket ? WEB_UI_ROUTE_HANDSHAKE : WEB_UI_ROUTE_PAGE;
}

// RFC 9110 etagc: 0x21, 0x23-0x7e (and obs-text, left out here).
static bool _etag_char(char c) {
    unsigned char u = (unsigned char)c;
    return u == 0x21 || (u >= 0x23 && u <= 0x7e);
}

bool web_ui_etag(char* out, size_t out_len, const char* version, uint32_t crc) {
    static const char hex[] = "0123456789abcdef";
    if (out == NULL || out_len == 0) return false;
    out[0] = '\0';
    if (version == NULL) version = "";

    size_t vlen = strnlen(version, ETAG_VERSION_MAX);
    // Quote, version, dash, 8 digits, quote, terminator.
    if (out_len < vlen + 12) return false;

    size_t n = 0;
    out[n++] = '"';
    for (size_t i = 0; i < vlen; i++) {
        out[n++] = _etag_char(version[i]) ? version[i] : '_';
    }
    out[n++] = '-';
    for (int shift = 28; shift >= 0; shift -= 4) {
        out[n++] = hex[(crc >> shift) & 0xf];
    }
    out[n++] = '"';
    out[n] = '\0';
    return true;
}

static bool _ows(char c) {
    return c == ' ' || c == '\t';
}

bool web_ui_etag_matches(const char* header, const char* etag) {
    if (header == NULL || etag == NULL) return false;

    // Our tag without its quotes.
    size_t etag_len = strlen(etag);
    if (etag_len < 2 || etag[0] != '"' || etag[etag_len - 1] != '"') return false;
    const char* want = etag + 1;
    size_t want_len = etag_len - 2;

    const char* p = header;
    while (*p != '\0') {
        while (_ows(*p) || *p == ',') p++;
        if (*p == '\0') break;

        if (*p == '*') {
            const char* q = p + 1;
            while (_ows(*q)) q++;
            if (*q == '\0' || *q == ',') return true;
        } else {
            const char* q = p;
            if (q[0] == 'W' && q[1] == '/') q += 2;
            if (*q == '"') {
                const char* start = q + 1;
                const char* end = strchr(start, '"');
                if (end == NULL) return false; // unterminated: nothing after it can be read
                if ((size_t)(end - start) == want_len && memcmp(start, want, want_len) == 0) {
                    return true;
                }
                p = end + 1;
            }
        }
        // On to the next member (also past one that was not a quoted tag).
        while (*p != '\0' && *p != ',') p++;
    }
    return false;
}

size_t web_ui_response_head(
    char* out, size_t out_len, bool not_modified, const char* cache_control, const char* etag,
    size_t content_length
) {
    if (out == NULL || out_len == 0) return 0;
    if (cache_control == NULL) cache_control = "no-cache";
    bool has_etag = etag != NULL && etag[0] != '\0';
    int n;
    if (not_modified) {
        n = snprintf(
            out, out_len,
            "HTTP/1.1 304 Not Modified\r\nCache-Control: %s\r\n%s%s%sConnection: close\r\n\r\n",
            cache_control, has_etag ? "ETag: " : "", has_etag ? etag : "", has_etag ? "\r\n" : ""
        );
    } else {
        n = snprintf(
            out, out_len,
            "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
            "Content-Encoding: gzip\r\nContent-Length: %lu\r\nCache-Control: %s\r\n"
            "%s%s%sConnection: close\r\n\r\n",
            (unsigned long)content_length, cache_control, has_etag ? "ETag: " : "",
            has_etag ? etag : "", has_etag ? "\r\n" : ""
        );
    }
    if (n < 0 || (size_t)n >= out_len) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

web_ui_tx_result_t web_ui_send_all(
    const web_ui_tx_t* tx, const uint8_t* buf, size_t len, size_t slice, int64_t deadline_ms
) {
    while (len > 0) {
        int64_t left = deadline_ms - tx->now_ms(tx->ctx);
        if (left <= 0) return WEB_UI_TX_TIMEOUT;
        int ready = tx->wait_writable(tx->ctx, left);
        if (ready == 0) return WEB_UI_TX_TIMEOUT;
        if (ready < 0) return WEB_UI_TX_FAIL;
        // wait_writable may return a little late (the scheduler's tick): no write after the end.
        if (tx->now_ms(tx->ctx) >= deadline_ms) return WEB_UI_TX_TIMEOUT;

        size_t n = len < slice ? len : slice;
        int sent = tx->send(tx->ctx, buf, n);
        if (sent <= 0) return WEB_UI_TX_FAIL;
        if ((size_t)sent > n) sent = (int)n;
        buf += sent;
        len -= (size_t)sent;
    }
    return WEB_UI_TX_OK;
}
