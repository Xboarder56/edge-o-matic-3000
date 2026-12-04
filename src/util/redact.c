#include "util/redact.h"
#include <string.h>

#define MARK_LEN (sizeof(REDACT_MARK) - 1)

static size_t put_stars(char* out, size_t hidden_len) {
    size_t n = hidden_len < MARK_LEN ? hidden_len : MARK_LEN;
    memset(out, '*', n);
    return n;
}

size_t redact_value(char* text, const char* secret) {
    size_t len = strlen(text);
    size_t secret_len = secret ? strlen(secret) : 0;
    if (secret_len == 0 || secret_len > len) return len;

    size_t r = 0, w = 0;
    while (r < len) {
        if (len - r >= secret_len && memcmp(text + r, secret, secret_len) == 0) {
            w += put_stars(text + w, secret_len);
            r += secret_len;
        } else {
            text[w++] = text[r++];
        }
    }
    text[w] = '\0';
    return w;
}

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

size_t redact_json_member(char* text, const char* key) {
    size_t len = strlen(text);
    size_t key_len = strlen(key);
    size_t r = 0, w = 0;

    while (r < len) {
        // "key", any letter case, then optional space, a colon, optional space, an opening quote.
        bool match = text[r] == '"' && len - r >= key_len + 2 && text[r + 1 + key_len] == '"';
        for (size_t i = 0; match && i < key_len; i++) {
            match = lower(text[r + 1 + i]) == lower(key[i]);
        }

        size_t value = r + key_len + 2;
        if (match) {
            while (value < len && is_space(text[value])) value++;
            match = value < len && text[value] == ':';
        }
        if (match) {
            value++;
            while (value < len && is_space(text[value])) value++;
            match = value < len && text[value] == '"';
        }
        if (!match) {
            text[w++] = text[r++];
            continue;
        }

        // Keep everything up to and including the opening quote, then hide the value.
        value++;
        memmove(text + w, text + r, value - r);
        w += value - r;

        size_t end = value;
        while (end < len && text[end] != '"') {
            end += (text[end] == '\\' && end + 1 < len) ? 2 : 1;
        }
        w += put_stars(text + w, end - value);
        r = end;
    }

    text[w] = '\0';
    return w;
}

size_t redact_cut_partial(char* text, const char* secret) {
    size_t len = strlen(text);
    size_t secret_len = secret ? strlen(secret) : 0;
    if (secret_len < 2) return len;

    size_t longest = secret_len - 1 < len ? secret_len - 1 : len;
    for (size_t n = longest; n >= 1; n--) {
        if (memcmp(text + len - n, secret, n) == 0) {
            text[len - n] = '\0';
            return len - n;
        }
    }
    return len;
}

size_t redact_console_output(char* text, const char* wifi_key, bool truncated) {
    redact_json_member(text, "wifi_key");
    size_t len = redact_value(text, wifi_key);
    if (truncated) len = redact_cut_partial(text, wifi_key);
    return len;
}

bool redact_mentions_secret(const char* text) {
    static const char name[] = "wifi_key";
    if (text == NULL) return false;

    for (const char* p = text; *p != '\0'; p++) {
        // A JSON \u escape can spell any letter of the name ("wifi\u005fkey" is "wifi_key" to
        // the parser), so text with one is treated as naming it.
        if (p[0] == '\\' && p[1] == 'u') return true;
        size_t i = 0;
        while (name[i] != '\0' && lower(p[i]) == name[i]) i++;
        if (name[i] == '\0') return true;
    }
    return false;
}
