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
 * Well-formedness check for JSON that arrives in pieces (a chunked upload): feed every piece, then
 * ask whether the whole text was one complete JSON value.
 *
 * It follows the grammar for structure (brackets, commas, colons, strings and their escapes,
 * true/false/null) and is as lenient as cJSON about numbers (any run of digits, signs, '.', 'e')
 * and about control characters inside strings. A leading UTF-8 byte order mark and whitespace
 * around the value are accepted; anything else after the value is not.
 */
typedef struct {
    uint64_t objects; // bit n set: the open bracket at depth n+1 is an object, else an array
    uint8_t depth;
    uint8_t max_depth;
    uint8_t state;
    uint8_t count;       // progress inside a literal, a \u escape or the byte order mark
    uint8_t literal;     // which of true/false/null is being read
    bool string_is_key;
    bool require_object; // the top-level value must be an object
    bool started;        // a first byte has been seen
} json_check_t;

/** max_depth above JSON_CHECK_MAX_DEPTH is taken as JSON_CHECK_MAX_DEPTH. */
void json_check_init(json_check_t* check, uint8_t max_depth, bool require_object);
/** @return false as soon as the text cannot be valid JSON any more; later calls stay false. */
bool json_check_feed(json_check_t* check, const char* data, size_t len);
/** @return true if everything fed so far is exactly one complete JSON value. */
bool json_check_complete(const json_check_t* check);

#ifdef __cplusplus
}
#endif

#endif
