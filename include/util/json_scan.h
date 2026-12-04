#ifndef __util__json_scan_h
#define __util__json_scan_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * JSON checks that need no memory and no recursion, for text that has not been parsed yet.
 * No dependencies, so the native tests build this file as it is.
 */

/**
 * Deepest nesting of objects and arrays in a JSON text, counted without parsing it. Brackets
 * inside strings do not count. The text need not be valid JSON: this only answers "how deep would
 * a parser recurse".
 *
 * cJSON recurses once per level (128 bytes of stack each on the ESP32) and accepts 1000 levels,
 * far more than the HTTP server task's 4 KB stack holds, so callers check the depth first.
 */
int json_scan_depth(const char* text, size_t len);

/** Deepest nesting json_check_t can follow. */
#define JSON_CHECK_MAX_DEPTH 64

/**
 * A string member of the top-level object to copy out while checking, such as a plugin's
 * "version". `out` receives the value of the first member named `key`, if that value is a string
 * without escapes that fits `out_size` with its terminator; otherwise it stays empty. Names are
 * compared as cJSON_GetObjectItem() compares them (escapes decoded, ASCII letter case ignored),
 * so this is the member a later cJSON_GetObjectItem(root, key) returns.
 */
typedef struct {
    const char* key; // ASCII, at most JSON_CHECK_KEY_MAX characters
    char* out;
    size_t out_size;
    bool seen;  // a member of this name has been read
    bool found; // and its value was copied to `out`
} json_capture_t;

#define JSON_CHECK_KEY_MAX 15

/**
 * Well-formedness check for JSON that arrives in pieces (a chunked upload): feed every piece, then
 * ask whether the whole text was one complete JSON value.
 *
 * It follows the JSON grammar: brackets, commas, colons, strings and their escapes (a \u escape
 * for half of a surrogate pair must be followed by the other half), numbers, true/false/null. It
 * is meant to accept nothing that cJSON, which reads the file later, would refuse: numbers are
 * limited to the 63 characters cJSON reads, and a NUL inside a string is refused, written as a
 * byte or as \u0000 (cJSON would cut the string short there). Other control
 * characters inside strings are accepted, as cJSON accepts them. A leading UTF-8 byte order mark
 * and whitespace around the value are accepted; anything else after the value is not.
 */
typedef struct {
    uint64_t objects; // bit n set: the open bracket at depth n+1 is an object, else an array
    json_capture_t* captures;
    uint16_t hex;        // value of the \u escape being read
    uint8_t capture_count;
    int8_t capture;      // captures[] index of the top-level key just read, or -1
    uint8_t out_len;     // characters copied of the value being captured
    uint8_t key_len;     // characters of the top-level key being read; above the maximum: no match
    char key[JSON_CHECK_KEY_MAX + 1];
    uint8_t depth;
    uint8_t max_depth;
    uint8_t state;
    uint8_t count;       // progress inside a literal, a \u escape, a number or the byte order mark
    uint8_t literal;     // which of true/false/null is being read
    uint8_t number;      // which part of a number is being read
    bool string_is_key;
    bool capturing;      // the string being read is a value to copy out
    bool need_low;       // a \u escape for the first half of a surrogate pair was just read
    bool require_object; // the top-level value must be an object
    bool started;        // a first byte has been seen
} json_check_t;

/** max_depth above JSON_CHECK_MAX_DEPTH is taken as JSON_CHECK_MAX_DEPTH. */
void json_check_init(json_check_t* check, uint8_t max_depth, bool require_object);
/**
 * Copy out top-level string members while checking. Call after json_check_init() and before the
 * first json_check_feed(); `captures` must stay valid while the check is fed. Clears every `out`.
 */
void json_check_capture(json_check_t* check, json_capture_t* captures, size_t count);
/** @return false as soon as the text cannot be valid JSON any more; later calls stay false. */
bool json_check_feed(json_check_t* check, const char* data, size_t len);
/** @return true if everything fed so far is exactly one complete JSON value. */
bool json_check_complete(const json_check_t* check);

#ifdef __cplusplus
}
#endif

#endif
