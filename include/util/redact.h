#ifndef __util__redact_h
#define __util__redact_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

/**
 * Keeps a secret (the Wi-Fi password) out of text that leaves the device, such as the output of a
 * console command run over the network. No dependencies, so the native tests build this file as
 * it is.
 *
 * All functions work in place on a NUL-terminated buffer, never make the text longer, and return
 * the new length.
 */

/** What a hidden value is replaced with (shorter values get as many stars as they had bytes). */
#define REDACT_MARK "********"

/** Replace every occurrence of `secret` with stars. An empty or NULL secret changes nothing. */
size_t redact_value(char* text, const char* secret);

/**
 * Replace the string value of every JSON member named `key` ("key": "value") with stars, whatever
 * the value is. An unterminated value (cut off by a size limit) is hidden up to the end.
 */
size_t redact_json_member(char* text, const char* key);

/**
 * For text that was cut off by a size limit: if it ends with the beginning of `secret` (one
 * character or more, but not the whole of it), remove that ending.
 */
size_t redact_cut_partial(char* text, const char* secret);

/**
 * All of the above for console output: the current Wi-Fi password wherever it appears, and the
 * value of any "wifi_key" member (a saved config file may hold an older password).
 *
 * @param truncated the text was cut off by a size limit.
 */
size_t redact_console_output(char* text, const char* wifi_key, bool truncated);

/**
 * True if text names the Wi-Fi password setting in any letter case, or contains a JSON \u escape,
 * which could spell the name without its letters appearing (for keeping it out of logs).
 */
bool redact_mentions_secret(const char* text);

#ifdef __cplusplus
}
#endif

#endif
