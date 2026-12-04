#include "actions/http.h"
#include "bluetooth_manager.h"
#include "drivers/plugin_driver.h"
#include "esp_log.h"
#include "menus/common.h"
#include "ui/menu.h"
#include "ui/toast.h"
#include "ui/ui.h"
#include "util/i18n.h"
#include <stdbool.h>
#include <string.h>

static bool _scanning = false;
static const char* TAG = "bluetooth_scan_menu";

static void update_scan_item(const ui_menu_t* m);

typedef struct {
    const ble_addr_t* addr;
    bool found;
} bound_find_t;

// Called within the driver instance walk, which pins the peer.
static void find_bound_cb(peer_t* peer, void* arg) {
    bound_find_t* f = (bound_find_t*)arg;
    if (ble_addr_cmp(&peer->addr, f->addr) == 0) f->found = true;
}

// Whether a driver plugin holds a live connection to this address.
static bool is_bound(const ble_addr_t* addr) {
    bound_find_t f = { .addr = addr, .found = false };
    plugin_driver_enumerate(find_bound_cb, &f);
    return f.found;
}

static void on_pair_start(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    if (m == NULL || item == NULL || item->arg == NULL) return;
    const peer_t* listed = (const peer_t*)item->arg;

    // Each attempt connects a fresh peer; the item keeps its own copy, which only the menu frees
    // (item->freer). The attempt's peer must outlive the menu: NimBLE stores it as the GAP
    // callback arg, and the driver instance references it via ble_conn_ctx_t. Once handed to
    // bluetooth_manager_connect() it is freed below, or on the plugin task once its link has
    // ended, or (no result from the stack) by bluetooth_manager. The item never points at it, so
    // selecting the item again after any outcome only reads the menu's copy.
    peer_t* peer = (peer_t*)calloc(1, sizeof(peer_t));
    if (peer == NULL) {
        ESP_LOGE(TAG, "No memory for a connection attempt");
        ui_toast("%s", _("Failed to connect."));
        return;
    }
    peer->addr = listed->addr;
    memcpy(peer->name, listed->name, sizeof(peer->name));
    peer->conn_handle = BLE_HS_CONN_HANDLE_NONE;

    int rc;
    ui_toast_blocking("%s", _("Connecting..."));

    _scanning = false;
    update_scan_item(m);

    // Connecting and discovering services need memory; an HTTPS request can take most of it.
    // Keep new HTTPS requests from starting and let a running one finish first.
    action_http_hold_tls(true);
    if (!action_http_wait_tls_idle(HTTP_REQUEST_MAX_MS)) {
        ESP_LOGW(TAG, "HTTPS request still running; connecting anyway");
    }

    // The link can drop as soon as it is up; keep the plugin task from freeing peer until the
    // claim is done. Ended on every path below before peer is freed or let go.
    plugin_driver_claim_begin(peer);
    rc = bluetooth_manager_connect(peer);

    if (rc == BLE_HS_EDONE) {
        // NimBLE still has a link to this address: either a driver has it, or it is a link that
        // is being dropped (e.g. no driver matched it a moment ago).
        plugin_driver_claim_end();
        bool bound = is_bound(&peer->addr);
        free(peer); // No GAP events — we must free
        if (bound) {
            ui_toast("%s", _("Already connected."));
        } else {
            ui_toast("%s", _("Still disconnecting. Try again."));
        }
    } else if (rc == BLUETOOTH_CONNECT_NO_RESULT) {
        // NimBLE never reported the outcome and may still reference peer: bluetooth_manager owns
        // it now and frees it when the result arrives or Bluetooth stops.
        plugin_driver_claim_end();
        ESP_LOGE(TAG, "Failed to connect: no result from the Bluetooth stack");
        ui_toast("%s", _("Failed to connect."));
    } else if (rc != 0) {
        plugin_driver_claim_end();
        ESP_LOGE(TAG, "Failed to connect: %d", rc);
        free(peer); // Connect failed, no GAP events — we must free
        ui_toast(_("Failed to connect: %d"), rc);
    } else {
        bool claimed = plugin_driver_try_claim(peer);
        plugin_driver_claim_end(); // peer may be freed from here on
        action_http_hold_tls(false);

        if (!claimed) {
            // try_claim has already dropped the link; the peer is freed once it is down.
            ui_toast("%s", _("Unable to find suitable driver."));
            return;
        }

        ui_toast("%s", _("Connected!"));
        ui_close_menu();
        // TODO: open bt devices menu
        return;
    }

    action_http_hold_tls(false);
}

static void on_scan_result(peer_t* peer, void* arg) {
    const ui_menu_t* m = (const ui_menu_t*)arg;

    // Pre-filter: only surface devices that at least one loaded ble_driver can claim.
    // This avoids cluttering the list with unpairable devices.
    if (!plugin_driver_can_handle_name(peer->name)) {
        ESP_LOGD(TAG, "Scan: skipping '%s' (no matching driver)", peer->name);
        return;
    }

    peer_t* peer_cpy = (peer_t*)malloc(sizeof(peer_t));
    if (peer_cpy == NULL) return;

    memcpy(peer_cpy, peer, sizeof(peer_t));

    ui_menu_item_t* item = ui_menu_add_item(m, peer->name, on_pair_start, peer_cpy);
    if (item == NULL) return;
    item->freer = free;
}

static void on_scan_start(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    _scanning = true;
    ui_menu_clear(m);
    update_scan_item(m);
    bluetooth_manager_start_scan(on_scan_result, (void*)m);
}

static void on_scan_stop(const ui_menu_t* m, const ui_menu_item_t* item, UI_MENU_ARG_TYPE arg) {
    _scanning = false;
    update_scan_item(m);
    bluetooth_manager_stop_scan();
}

static const ui_menu_item_t scan_start_item = {
    StaticMenuItemValues("Start Scan...", on_scan_start, NULL),
    .select_str = "START",
};

static const ui_menu_item_t scan_stop_item = {
    StaticMenuItemValues("Scanning for Devices...", on_scan_stop, NULL),
    .select_str = "STOP",
};

static void update_scan_item(const ui_menu_t* m) {
    if (!_scanning) {
        ui_menu_replace_item_at(m, 0, &scan_start_item);
    } else {
        ui_menu_replace_item_at(m, 0, &scan_stop_item);
    }
}

static void on_open(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    _scanning = false;
    ui_menu_add_node(m, &scan_start_item, NULL);
    bluetooth_manager_start_advertising();
}

static void on_close(const ui_menu_t* m, UI_MENU_ARG_TYPE arg) {
    bluetooth_manager_stop_scan();
    bluetooth_manager_stop_advertising();
}

DYNAMIC_MENU_BASE(BLUETOOTH_SCAN_MENU, "Scan for Devices", on_open, .on_close = on_close);