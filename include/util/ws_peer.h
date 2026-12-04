#ifndef __util__ws_peer_h
#define __util__ws_peer_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * The WebSocket server listens on an IPv6 socket that also takes IPv4 (lwIP dual stack), so
 * getpeername gives an IPv4 client as the IPv4-mapped address ::ffff:a.b.c.d. No dependencies, so
 * the native tests build this file as it is.
 *
 * Writes "a.b.c.d" for such an address (`addr` is the 16 bytes of the IPv6 address, network
 * order).
 * @return false, with `out` left empty, if `addr` is not IPv4-mapped or `out` is too small (16
 *         bytes always suffice).
 */
bool ws_peer_ipv4_text(const uint8_t addr[16], char* out, size_t size);

#ifdef __cplusplus
}
#endif

#endif
