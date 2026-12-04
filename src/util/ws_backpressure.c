#include "util/ws_backpressure.h"

ws_readings_verdict_t ws_readings_verdict(size_t free_heap, bool socket_writable) {
    // Heap first: below the floor nothing is sent to anyone, whatever the socket says.
    if (free_heap < WS_READINGS_MIN_FREE_HEAP) return WS_READINGS_DROP_LOW_HEAP;
    if (!socket_writable) return WS_READINGS_DROP_BACKLOG;
    return WS_READINGS_SEND;
}

bool ws_stall_expired(int64_t* since_ms, int64_t now_ms, int64_t timeout_ms) {
    if (*since_ms == 0) *since_ms = now_ms;
    return now_ms - *since_ms >= timeout_ms;
}
