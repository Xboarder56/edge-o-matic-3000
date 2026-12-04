#include "util/ble_links.h"

bool ble_links_any(const ble_links_t* l) {
    return l->pending || l->up_count != 0 || l->releasing != 0;
}

unsigned ble_links_count(const ble_links_t* l) {
    return (l->pending ? 1u : 0u) + l->up_count + l->releasing;
}

void ble_links_attempt_begin(ble_links_t* l, void* peer) {
    l->pending = true;
    l->pending_peer = peer;
}

void ble_links_attempt_failed(ble_links_t* l) {
    l->pending = false;
    l->pending_peer = NULL;
}

bool ble_links_attempt_give_up(ble_links_t* l) {
    if (!l->pending) return false;

    l->abandoned_peer = l->pending_peer;
    l->pending = false;
    l->pending_peer = NULL;
    return true;
}

// Removes the link with this handle; returns whether there was one.
static bool remove_link(ble_links_t* l, uint16_t handle) {
    for (uint8_t i = 0; i < l->up_count; i++) {
        if (l->up[i].handle != handle) continue;
        l->up[i] = l->up[--l->up_count];
        return true;
    }

    return false;
}

ble_links_connect_t ble_links_on_connect(
    ble_links_t* l, void* peer, bool up, uint16_t handle, void** free_peer
) {
    *free_peer = NULL;

    // The stack runs one connect procedure at a time, so an event that is not for the awaited
    // attempt belongs to one that was given up.
    bool current = l->pending && l->pending_peer == peer;

    if (current) {
        l->pending = false;
        l->pending_peer = NULL;
    } else if (peer != NULL && l->abandoned_peer == peer) {
        // Its result is in: on an error nothing references the peer any more; a link that came
        // up owns it from here (freed when the link has been released).
        l->abandoned_peer = NULL;
        if (!up) *free_peer = peer;
    }

    if (up) {
        // A handle is reused only after its DISCONNECT, which removes it; should one be listed
        // still, that link is gone.
        remove_link(l, handle);

        if (l->up_count < BLE_LINKS_MAX) {
            l->up[l->up_count].handle = handle;
            l->up[l->up_count].peer = peer;
            l->up_count++;
        }
    }

    if (current) return up ? BLE_LINKS_CURRENT_UP : BLE_LINKS_CURRENT_FAILED;
    return up ? BLE_LINKS_STALE_UP : BLE_LINKS_STALE_FAILED;
}

bool ble_links_on_disconnect(ble_links_t* l, uint16_t handle, void* peer) {
    // Only a link that is listed is handed over, so a repeated event can't be counted twice.
    if (!remove_link(l, handle) || peer == NULL) return false;

    l->releasing++;
    return true;
}

void ble_links_released(ble_links_t* l) {
    if (l->releasing > 0) l->releasing--;
}

size_t ble_links_stopped(ble_links_t* l, void** peers, void** free_peer) {
    size_t count = 0;

    for (uint8_t i = 0; i < l->up_count; i++) {
        if (l->up[i].peer == NULL) continue;
        peers[count++] = l->up[i].peer;
        l->releasing++;
    }

    l->up_count = 0;
    l->pending = false;
    l->pending_peer = NULL;

    *free_peer = l->abandoned_peer;
    l->abandoned_peer = NULL;
    return count;
}

size_t ble_links_handles(const ble_links_t* l, uint16_t* handles) {
    for (uint8_t i = 0; i < l->up_count; i++) handles[i] = l->up[i].handle;
    return l->up_count;
}
