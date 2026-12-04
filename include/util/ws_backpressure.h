#ifndef __util__ws_backpressure_h
#define __util__ws_backpressure_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Whether a readings frame goes out to a WebSocket client, and when a client that cannot take
 * frames counts as stalled. No dependencies, so the native tests build this file as it is.
 *
 * Readings are the only frames ever held back here: events and command replies always go out.
 * The memory a stream can hold is not in our queue (at most one readings frame waits there) but
 * in the network stack: every frame becomes a TCP segment of its own (TCP_NODELAY), and lwIP
 * keeps a full-MSS buffer of about 1.5 KB for each until the client acknowledges it, plus the
 * Wi-Fi driver's copy while it waits for air time. doc/WebSocket.md, "Memory and dropped
 * readings".
 */

/**
 * Free internal heap (as getState's freeHeap reports it) below which no readings frame is built
 * or sent. Devices with plugins and Bluetooth have run at 32 KB free, so a higher floor would stop
 * streams in normal use; below it there is still room for the largest reply path (a 4 KB inbound
 * frame, its parse tree and the printed reply, about 10 KB) and for the Wi-Fi driver's receive
 * buffers, while one client's send backlog (bounded by ws_readings_verdict) drains.
 */
#define WS_READINGS_MIN_FREE_HEAP 20480

typedef enum {
    WS_READINGS_SEND = 0,
    // Free heap is below WS_READINGS_MIN_FREE_HEAP.
    WS_READINGS_DROP_LOW_HEAP,
    // The client's socket is not writable: lwIP's own low-water mark, i.e. more than about half
    // of its 5760-byte send buffer, or 8 or more segments, are still waiting to be acknowledged.
    WS_READINGS_DROP_BACKLOG,
} ws_readings_verdict_t;

/** What to do with a readings frame that is due to a client. */
ws_readings_verdict_t ws_readings_verdict(size_t free_heap, bool socket_writable);

/**
 * Call each time a frame could not be handed to a client's socket. Starts the stall clock (*since_ms
 * 0 means not stalled) and returns true once it has run for timeout_ms or longer: then the client
 * is disconnected. Reset *since_ms to 0 whenever a frame goes out whole.
 */
bool ws_stall_expired(int64_t* since_ms, int64_t now_ms, int64_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif
