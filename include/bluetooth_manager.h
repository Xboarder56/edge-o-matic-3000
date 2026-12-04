#ifndef __edge_o_matic__bluetooth_manager_h
#define __edge_o_matic__bluetooth_manager_h

#ifdef __cplusplus
extern "C" {
#endif

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include <stdbool.h>
#include <stdint.h>

struct peer_chr_node {
    struct ble_gatt_chr chr;
    struct peer_chr_node* next;
};

struct peer_svc_node {
    struct ble_gatt_svc svc;
    struct peer_chr_node* chrs;
    struct peer_svc_node* next;
};

typedef struct peer_discovery {
    struct peer_svc_node* svcs;
    struct peer_svc_node* disc_svc_next;
    int disc_svc_rc;
    SemaphoreHandle_t discover_sem;
} peer_discovery_t;

// TODO: Refactor the discovery into a discovery node, allow it to be freed afterward with
// peer_free_discovery or smth. Work on cleanup.
typedef struct peer {
    ble_addr_t addr;
    char name[BLE_HS_ADV_MAX_SZ];
    uint16_t conn_handle;
    void* driver_state;

    struct peer_svc_node* svcs;
    struct peer_svc_node* disc_svc_next;
    int disc_svc_rc;
    SemaphoreHandle_t discover_sem;

    // Link in the plugin driver's list of disconnected peers awaiting cleanup.
    struct peer* next_released;
} peer_t;

typedef void (*bluetooth_manager_scan_callback_t)(peer_t* peer, void* arg);

// NimBLE asserts (halting the CPU) if it cannot allocate its controller and buffer pools.
#define BLUETOOTH_MIN_FREE_HEAP (50 * 1024)

// init/deinit do nothing when Bluetooth is already running / already stopped.
void bluetooth_manager_init(void);
// Stops Bluetooth. Refuses (returns false, Bluetooth stays on) while a connection is up: a plugin
// could still be calling NimBLE for it. Disconnect first with bluetooth_manager_disconnect_all().
// Returns whether Bluetooth is now stopped.
bool bluetooth_manager_deinit(void);
bool bluetooth_manager_is_running(void);
// Start Bluetooth only if enough memory is free; returns whether it is running.
bool bluetooth_manager_start(void);

// bluetooth_manager_connect() returns this only if NimBLE never reported the outcome of the
// attempt (not expected: it reports a timeout after 30 s). The caller must then NOT free the
// peer, because NimBLE may still reference it as the GAP callback argument. The attempt no longer
// counts as a connection, and bluetooth_manager owns the peer from then on: should its result
// still arrive, a link that came up is dropped (and the peer is freed once it is down, as for any
// link) and after an error the peer is freed; if no result ever arrives, it is freed when
// Bluetooth is turned off.
#define BLUETOOTH_CONNECT_NO_RESULT (-1)
bool bluetooth_manager_has_connections(void);

// Bounds of the wait in bluetooth_manager_disconnect_all() (see there).
#define BLUETOOTH_DISCONNECT_MIN_WAIT_MS 3000
#define BLUETOOTH_DISCONNECT_MARGIN_MS 1000
#define BLUETOOTH_DISCONNECT_MAX_WAIT_MS 10000
// Extra time once every link is down but the plugin task is still releasing one.
#define BLUETOOTH_DISCONNECT_RELEASE_EXTRA_MS 2000

// Asks every connected accessory to disconnect (every link that is up, whether a plugin claimed
// it or not), then waits (polling) until each connection has been
// released: the plugin's disconnect handler has run and the peer is freed. The wait lasts as long
// as the slowest link may take to end (its supervision timeout plus a margin, at least 3 s, at
// most 10 s), so it times out only if the stack misbehaves. The release happens on the plugin
// task, so call this from another task, and before update mode pauses the plugin task. Returns
// whether no connection is left.
bool bluetooth_manager_disconnect_all(void);

void bluetooth_manager_start_advertising(void);
void bluetooth_manager_stop_advertising(void);
void bluetooth_manager_start_scan(bluetooth_manager_scan_callback_t on_result, void* arg);
int bluetooth_manager_stop_scan(void);
int bluetooth_manager_connect(peer_t* peer);
int bluetooth_manager_disconnect(peer_t* peer);
int bluetooth_manager_discover_all(peer_t* peer);

// Frees a peer whose connection has ended (its discovery results and the peer itself) and ends
// its count in bluetooth_manager_has_connections(). The plugin driver calls this on the plugin
// task once nothing references the peer any more.
void bluetooth_manager_free_peer(peer_t* peer);

#ifdef __cplusplus
}
#endif

#endif
