#include "util/json_scan.h"

int json_scan_depth(const char* text, size_t len) {
    int depth = 0, deepest = 0;
    bool in_string = false, escaped = false;

    for (size_t i = 0; i < len; i++) {
        char c = text[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            if (++depth > deepest) deepest = depth;
        } else if (c == '}' || c == ']') {
            if (depth > 0) depth--;
        }
    }

    return deepest;
}

enum {
    JS_VALUE,        // a value must follow
    JS_VALUE_OR_END, // just after '[': a value or ']'
    JS_KEY_OR_END,   // just after '{': a key or '}'
    JS_KEY,          // after ',' in an object
    JS_COLON,        // after a key
    JS_AFTER,        // after a value inside an object or array
    JS_STRING,
    JS_ESCAPE,
    JS_HEX,
    JS_NUMBER,
    JS_LITERAL,
    JS_DONE, // the top-level value is complete
    JS_BOM,  // inside a leading byte order mark
    JS_FAIL,
};

static const char* const LITERALS[] = { "true", "false", "null" };
static const unsigned char BOM[] = { 0xEF, 0xBB, 0xBF };

static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool is_number_char(char c) {
    return (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E';
}

static bool is_hex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool top_is_object(const json_check_t* check) {
    return check->depth > 0 && ((check->objects >> (check->depth - 1)) & 1u);
}

static void value_done(json_check_t* check) {
    check->state = check->depth == 0 ? JS_DONE : JS_AFTER;
}

static void open_bracket(json_check_t* check, bool object) {
    if (check->depth >= check->max_depth) {
        check->state = JS_FAIL;
        return;
    }
    uint64_t bit = (uint64_t)1 << check->depth;
    if (object) {
        check->objects |= bit;
    } else {
        check->objects &= ~bit;
    }
    check->depth++;
    check->state = object ? JS_KEY_OR_END : JS_VALUE_OR_END;
}

static void close_bracket(json_check_t* check, bool object) {
    if (check->depth == 0 || top_is_object(check) != object) {
        check->state = JS_FAIL;
        return;
    }
    check->depth--;
    value_done(check);
}

static void start_string(json_check_t* check, bool is_key) {
    check->string_is_key = is_key;
    check->state = JS_STRING;
}

static void start_value(json_check_t* check, char c) {
    if (check->depth == 0 && check->require_object && c != '{') {
        check->state = JS_FAIL;
    } else if (c == '{') {
        open_bracket(check, true);
    } else if (c == '[') {
        open_bracket(check, false);
    } else if (c == '"') {
        start_string(check, false);
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        check->state = JS_NUMBER;
    } else if (c == 't' || c == 'f' || c == 'n') {
        check->literal = c == 't' ? 0 : (c == 'f' ? 1 : 2);
        check->count = 1;
        check->state = JS_LITERAL;
    } else {
        check->state = JS_FAIL;
    }
}

static void feed_char(json_check_t* check, char c) {
    switch (check->state) {
    case JS_BOM:
        if ((unsigned char)c != BOM[check->count]) {
            check->state = JS_FAIL;
        } else if (++check->count == sizeof(BOM)) {
            check->state = JS_VALUE;
        }
        break;

    case JS_VALUE:
        if (!is_space(c)) start_value(check, c);
        break;

    case JS_VALUE_OR_END:
        if (c == ']') {
            close_bracket(check, false);
        } else if (!is_space(c)) {
            start_value(check, c);
        }
        break;

    case JS_KEY_OR_END:
    case JS_KEY:
        if (c == '"') {
            start_string(check, true);
        } else if (c == '}' && check->state == JS_KEY_OR_END) {
            close_bracket(check, true);
        } else if (!is_space(c)) {
            check->state = JS_FAIL;
        }
        break;

    case JS_COLON:
        if (c == ':') {
            check->state = JS_VALUE;
        } else if (!is_space(c)) {
            check->state = JS_FAIL;
        }
        break;

    case JS_AFTER:
        if (c == ',') {
            check->state = top_is_object(check) ? JS_KEY : JS_VALUE;
        } else if (c == '}') {
            close_bracket(check, true);
        } else if (c == ']') {
            close_bracket(check, false);
        } else if (!is_space(c)) {
            check->state = JS_FAIL;
        }
        break;

    case JS_STRING:
        if (c == '"') {
            if (check->string_is_key) {
                check->state = JS_COLON;
            } else {
                value_done(check);
            }
        } else if (c == '\\') {
            check->state = JS_ESCAPE;
        } else if (c == '\0') {
            check->state = JS_FAIL;
        }
        break;

    case JS_ESCAPE:
        if (c == 'u') {
            check->count = 0;
            check->state = JS_HEX;
        } else if (c == '"' || c == '\\' || c == '/' || c == 'b' || c == 'f' || c == 'n' ||
                   c == 'r' || c == 't') {
            check->state = JS_STRING;
        } else {
            check->state = JS_FAIL;
        }
        break;

    case JS_HEX:
        if (!is_hex(c)) {
            check->state = JS_FAIL;
        } else if (++check->count == 4) {
            check->state = JS_STRING;
        }
        break;

    case JS_NUMBER:
        if (!is_number_char(c)) {
            // The number ended one character ago; this one belongs to what follows it.
            value_done(check);
            feed_char(check, c);
        }
        break;

    case JS_LITERAL: {
        const char* word = LITERALS[check->literal];
        if (c != word[check->count]) {
            check->state = JS_FAIL;
        } else if (word[++check->count] == '\0') {
            value_done(check);
        }
        break;
    }

    case JS_DONE:
        if (!is_space(c)) check->state = JS_FAIL;
        break;

    default: break;
    }
}

void json_check_init(json_check_t* check, uint8_t max_depth, bool require_object) {
    *check = (json_check_t){
        .max_depth = max_depth > JSON_CHECK_MAX_DEPTH ? JSON_CHECK_MAX_DEPTH : max_depth,
        .state = JS_VALUE,
        .require_object = require_object,
    };
}

bool json_check_feed(json_check_t* check, const char* data, size_t len) {
    for (size_t i = 0; i < len && check->state != JS_FAIL; i++) {
        if (!check->started) {
            check->started = true;
            if ((unsigned char)data[i] == BOM[0]) {
                check->count = 1;
                check->state = JS_BOM;
                continue;
            }
        }
        feed_char(check, data[i]);
    }
    return check->state != JS_FAIL;
}

bool json_check_complete(const json_check_t* check) {
    // A number at the top level has no closing character of its own.
    return check->state == JS_DONE || (check->state == JS_NUMBER && check->depth == 0);
}
