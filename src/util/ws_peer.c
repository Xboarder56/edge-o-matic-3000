#include "util/ws_peer.h"

#include <stdio.h>

bool ws_peer_ipv4_text(const uint8_t addr[16], char* out, size_t size) {
    static const uint8_t prefix[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    if (size > 0) out[0] = '\0';
    for (size_t i = 0; i < sizeof(prefix); i++) {
        if (addr[i] != prefix[i]) return false;
    }
    int n = snprintf(out, size, "%u.%u.%u.%u", addr[12], addr[13], addr[14], addr[15]);
    if (n < 0 || (size_t)n >= size) {
        if (size > 0) out[0] = '\0';
        return false;
    }
    return true;
}
