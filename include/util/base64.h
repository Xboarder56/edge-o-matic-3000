#ifndef __util__base64_h
#define __util__base64_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

/**
 * Base64 (RFC 4648, standard alphabet, with '=' padding) for the chunked transfers of the
 * WebSocket API. No dependencies, so the native tests build this file as it is.
 */

/** Characters needed to encode len bytes, without the terminating NUL. */
#define BASE64_ENCODED_LEN(len) ((((len) + 2) / 3) * 4)

/**
 * @param out BASE64_ENCODED_LEN(len) + 1 bytes; NUL terminated.
 * @return the number of characters written, without the NUL.
 */
size_t base64_encode(const uint8_t* in, size_t len, char* out);

/**
 * Strict decoder: the length must be a multiple of four, only the standard alphabet is accepted
 * (no whitespace, no URL-safe characters), and padding only at the very end.
 *
 * out may be the same buffer as in: the output never overtakes the input.
 *
 * @return the number of bytes written, or -1 if the text is not valid or does not fit in out_size.
 */
int base64_decode(const char* in, size_t len, uint8_t* out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif
