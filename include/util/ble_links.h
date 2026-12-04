#ifndef __util__ble_links_h
#define __util__ble_links_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Bookkeeping of Bluetooth connections for bluetooth_manager.c: which connection attempt is being
 * waited for, which links are up, and which ended links the plugin task has still to release.
 * Plain data and arithmetic, no Bluetooth stack and no locking (the caller holds its lock around
 * every call), so the native tests can run every order of events (test_ble_links.c).
 *
 * "Something is connected" is never a separate counter that could drift. It is the sum of three
 * things that each have one way in and one way out:
 *
 *   attempt pending  ble_links_attempt_begin() .. the attempt's CONNECT event, a failed start
 *                    (ble_links_attempt_failed) or giving up (ble_links_attempt_give_up)
 *   link up          CONNECT event with success .. its DISCONNECT event, or the stack stopping
 *   releasing        DISCONNECT event (or the stack stopping) .. ble_links_released(), which the
 *                    plugin task calls when it has freed the peer
 *
 * A link is in exactly one of "up" and "releasing", so nothing can be counted twice or left
 * counted: when the stack has stopped, ble_links_stopped() moves what is still up to "releasing"
 * and hands those peers to the caller to queue for the plugin task.
 */

// At least the stack's connection limit (bluetooth_manager.c checks this at compile time).
#define BLE_LINKS_MAX 4

typedef struct {
    uint16_t handle;
    void* peer; // GAP callback argument of the link's attempt; may be NULL
} ble_link_t;

typedef struct {
    bool pending;       // bluetooth_manager_connect() is waiting for an attempt's result
    void* pending_peer; // that attempt's peer
    // Peer of an attempt that was given up, while the stack may still report its result. The
    // caller let go of it without freeing (the stack holds it as the callback argument); it is
    // freed when the result is an error or when the stack has stopped. One is enough: the stack
    // runs one connect procedure at a time. Should a second be given up meanwhile, the first is
    // no longer tracked and stays allocated, as before.
    void* abandoned_peer;
    ble_link_t up[BLE_LINKS_MAX];
    uint8_t up_count;
    uint16_t releasing;
} ble_links_t;

typedef enum {
    BLE_LINKS_CURRENT_UP,     // the awaited attempt succeeded: signal the waiting caller
    BLE_LINKS_CURRENT_FAILED, // the awaited attempt failed: signal the waiting caller
    BLE_LINKS_STALE_UP,       // an abandoned attempt's link came up: terminate it
    BLE_LINKS_STALE_FAILED,   // an abandoned attempt failed: free *free_peer if set
} ble_links_connect_t;

/** Whether anything is pending, up or being released. */
bool ble_links_any(const ble_links_t* l);

/** Pending attempt (0 or 1) + links up + links being released. */
unsigned ble_links_count(const ble_links_t* l);

/** bluetooth_manager_connect() starts an attempt for peer. */
void ble_links_attempt_begin(ble_links_t* l, void* peer);

/** The stack refused to start the attempt; no event follows. */
void ble_links_attempt_failed(ble_links_t* l);

/**
 * The caller stops waiting for the attempt's result. Returns false if the result came in first
 * (the event handler has taken the attempt; the caller reads its result instead).
 */
bool ble_links_attempt_give_up(ble_links_t* l);

/**
 * A CONNECT event. `peer` is the event's callback argument, `up` whether the link is up.
 * For BLE_LINKS_STALE_FAILED, *free_peer is the peer to free (nothing references it any more), or
 * NULL if this peer is not one that was given up.
 */
ble_links_connect_t ble_links_on_connect(
    ble_links_t* l, void* peer, bool up, uint16_t handle, void** free_peer
);

/**
 * A DISCONNECT event. Returns whether the link was handed over for release, in which case the
 * caller must queue its peer for the plugin task (which ends with ble_links_released()). A link
 * without a peer just ends.
 */
bool ble_links_on_disconnect(ble_links_t* l, uint16_t handle, void* peer);

/** The plugin task has freed a peer handed over by on_disconnect or stopped. */
void ble_links_released(ble_links_t* l);

/**
 * The stack has stopped, so no further event arrives. Every link still up (its DISCONNECT was
 * never delivered) moves to "releasing"; their peers are written to `peers` (room for
 * BLE_LINKS_MAX) for the caller to queue for the plugin task. Links without a peer just end. A
 * pending attempt is dropped. *free_peer receives an abandoned attempt's peer to free, or NULL.
 * Returns the number of peers written.
 */
size_t ble_links_stopped(ble_links_t* l, void** peers, void** free_peer);

/** Copies the handles of the links that are up (room for BLE_LINKS_MAX); returns how many. */
size_t ble_links_handles(const ble_links_t* l, uint16_t* handles);

#ifdef __cplusplus
}
#endif

#endif
