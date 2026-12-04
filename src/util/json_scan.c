#include "util/json_scan.h"
#include <string.h>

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

// Parts of a number: -? (0 | [1-9][0-9]*) (. [0-9]+)? ([eE] [+-]? [0-9]+)?
enum {
    NUM_MINUS,      // after '-': a digit must follow
    NUM_ZERO,       // after a leading 0
    NUM_INT,        // in the digits before the point
    NUM_POINT,      // after '.': a digit must follow
    NUM_FRACTION,   // in the digits after the point
    NUM_EXP,        // after 'e': a sign or a digit must follow
    NUM_EXP_SIGN,   // after the exponent's sign: a digit must follow
    NUM_EXP_DIGITS, // in the exponent's digits
    NUM_BAD,
};

// cJSON reads a number into a buffer of 64 bytes and stops there; what is left of a longer one
// then fails to parse.
#define NUMBER_MAX_CHARS 63

static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

static bool number_can_end(uint8_t part) {
    return part == NUM_ZERO || part == NUM_INT || part == NUM_FRACTION || part == NUM_EXP_DIGITS;
}

// The part of the number that `c` continues into, or NUM_BAD if it cannot follow.
static uint8_t number_next(uint8_t part, char c) {
    bool digit = is_digit(c), exp = c == 'e' || c == 'E';
    switch (part) {
    case NUM_MINUS: return digit ? (c == '0' ? NUM_ZERO : NUM_INT) : NUM_BAD;
    case NUM_ZERO: return c == '.' ? NUM_POINT : (exp ? NUM_EXP : NUM_BAD);
    case NUM_INT: return digit ? NUM_INT : (c == '.' ? NUM_POINT : (exp ? NUM_EXP : NUM_BAD));
    case NUM_POINT: return digit ? NUM_FRACTION : NUM_BAD;
    case NUM_FRACTION: return digit ? NUM_FRACTION : (exp ? NUM_EXP : NUM_BAD);
    case NUM_EXP: return digit ? NUM_EXP_DIGITS : (c == '+' || c == '-' ? NUM_EXP_SIGN : NUM_BAD);
    case NUM_EXP_SIGN:
    case NUM_EXP_DIGITS: return digit ? NUM_EXP_DIGITS : NUM_BAD;
    default: return NUM_BAD;
    }
}

static bool is_number_char(char c) {
    return is_digit(c) || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E';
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
    check->need_low = false;
    check->state = JS_STRING;

    if (check->depth != 1 || check->capture_count == 0) return;

    if (is_key) {
        check->key_len = 0;
    } else if (check->capture >= 0 && !check->captures[check->capture].found &&
               check->captures[check->capture].out_size > 0) {
        check->capturing = true;
        check->out_len = 0;
    }
}

// A character of a top-level key or of a value being copied out. `escaped` says it was written as
// an escape: keys are compared as the parser will read them, but a value written with an escape is
// left out rather than copied.
static void note_string_char(json_check_t* check, char c, bool escaped) {
    if (check->depth != 1 || check->capture_count == 0) return;

    if (check->string_is_key) {
        if (check->key_len <= JSON_CHECK_KEY_MAX) {
            if (check->key_len < JSON_CHECK_KEY_MAX) check->key[check->key_len] = c;
            check->key_len++;
        }
    } else if (check->capturing) {
        json_capture_t* capture = &check->captures[check->capture];
        if (!escaped && (size_t)check->out_len + 1 < capture->out_size &&
            check->out_len < UINT8_MAX) {
            capture->out[check->out_len++] = c;
        } else {
            capture->out[0] = '\0';
            check->capturing = false;
        }
    }
}

static char unescape(char c) {
    switch (c) {
    case 'b': return '\b';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    default: return c; // " \ /
    }
}

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

static bool same_name(const char* a, const char* b) {
    while (*a != '\0' && lower(*a) == lower(*b)) {
        a++;
        b++;
    }
    return lower(*a) == lower(*b);
}

static void end_string(json_check_t* check) {
    if (check->depth != 1 || check->capture_count == 0) return;

    if (check->string_is_key) {
        check->capture = -1;
        if (check->key_len > JSON_CHECK_KEY_MAX) return;
        check->key[check->key_len] = '\0';
        for (uint8_t i = 0; i < check->capture_count; i++) {
            json_capture_t* capture = &check->captures[i];
            // Only the first member of a name counts, whatever its value turns out to be.
            if (!capture->seen && same_name(check->key, capture->key)) {
                capture->seen = true;
                check->capture = (int8_t)i;
                break;
            }
        }
    } else if (check->capturing) {
        json_capture_t* capture = &check->captures[check->capture];
        capture->out[check->out_len] = '\0';
        capture->found = true;
        check->capturing = false;
    }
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
    } else if (c == '-' || is_digit(c)) {
        check->number = c == '-' ? NUM_MINUS : (c == '0' ? NUM_ZERO : NUM_INT);
        check->count = 1;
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
        if (c == '\\') {
            check->state = JS_ESCAPE;
        } else if (check->need_low || c == '\0') {
            // The second half of a surrogate pair must follow the first at once.
            check->state = JS_FAIL;
        } else if (c == '"') {
            end_string(check);
            if (check->string_is_key) {
                check->state = JS_COLON;
            } else {
                value_done(check);
            }
        } else {
            note_string_char(check, c, false);
        }
        break;

    case JS_ESCAPE:
        if (c == 'u') {
            check->count = 0;
            check->hex = 0;
            check->state = JS_HEX;
        } else if (!check->need_low &&
                   (c == '"' || c == '\\' || c == '/' || c == 'b' || c == 'f' || c == 'n' ||
                    c == 'r' || c == 't')) {
            note_string_char(check, unescape(c), true);
            check->state = JS_STRING;
        } else {
            check->state = JS_FAIL;
        }
        break;

    case JS_HEX:
        if (!is_hex(c)) {
            check->state = JS_FAIL;
            break;
        }
        check->hex = (uint16_t)(
            (check->hex << 4) | (is_digit(c) ? c - '0' : ((c | 0x20) - 'a' + 10))
        );
        if (++check->count == 4) {
            bool high = check->hex >= 0xD800 && check->hex <= 0xDBFF;
            bool low = check->hex >= 0xDC00 && check->hex <= 0xDFFF;
            // Halves of a surrogate pair come first half, second half, and never alone. \u0000
            // would end the string early for everything that reads it afterwards.
            if ((check->need_low ? !low : low) || check->hex == 0) {
                check->state = JS_FAIL;
            } else {
                // No wanted name has a character outside ASCII: 0x80 can only fail to match.
                note_string_char(check, check->hex < 0x80 ? (char)check->hex : (char)0x80, true);
                check->need_low = high;
                check->state = JS_STRING;
            }
        }
        break;

    case JS_NUMBER:
        if (is_number_char(c)) {
            check->number = number_next(check->number, c);
            if (check->number == NUM_BAD || ++check->count > NUMBER_MAX_CHARS) {
                check->state = JS_FAIL;
            }
        } else if (!number_can_end(check->number)) {
            check->state = JS_FAIL;
        } else {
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
        .capture = -1,
        .require_object = require_object,
    };
}

void json_check_capture(json_check_t* check, json_capture_t* captures, size_t count) {
    check->captures = captures;
    check->capture_count = count > INT8_MAX ? INT8_MAX : (uint8_t)count;
    for (uint8_t i = 0; i < check->capture_count; i++) {
        captures[i].seen = false;
        captures[i].found = false;
        if (captures[i].out_size > 0) captures[i].out[0] = '\0';
    }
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
    return check->state == JS_DONE ||
           (check->state == JS_NUMBER && check->depth == 0 && number_can_end(check->number));
}
