#include "bluetooth_manager.h"
#include "config.h"
#include "console/console.h"
#include "drivers/plugin_driver.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_nimble_hci.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include <string.h>

static const char* TAG = "bluetooth_manager";
static bluetooth_manager_scan_callback_t _scan_callback;
static void* _scan_arg;
static SemaphoreHandle_t _ble_connect_sem;
// Changed only from the main task (boot, Networking menu, Update menu).
static bool _running;
// Outcome of the current connection attempt, written by the GAP event handler (NimBLE host task)
// just before it signals _ble_connect_sem.
static volatile int _connect_status;
// Includes a connection from submission until failure or completion of disconnect cleanup.
// A peer is counted even when no plugin has claimed it.
//
// Accounting. Invariant, under connection_lock:
//   connections == (attempt_state == ATTEMPT_PENDING ? 1 : 0)
//                  + links whose CONNECT success was seen and whose release has not finished.
//  - bluetooth_manager_connect() adds 1 and sets PENDING. PENDING is cleared exactly once, each
//    time with its matching change: ble_gap_connect() fails (no event follows): -1; the CONNECT
//    event for it arrives first: -1 on an error, kept on success (the link now holds it); or
//    it gives up waiting (BLUETOOTH_CONNECT_NO_RESULT): -1, attempt marked abandoned.
//  - Any other CONNECT event (one for an abandoned attempt): nothing on an error; +1 on success
//    (the link holds it), and the link is terminated since nobody owns it.
//  - A link's DISCONNECT ends its count: on the plugin task (bluetooth_manager_free_peer()) or
//    directly when the event carries no peer.
// The give-up and the handler test and change attempt_state in one critical section, so exactly
// one of them clears PENDING. This holds whichever attempt an event is attributed to.
static portMUX_TYPE connection_lock = portMUX_INITIALIZER_UNLOCKED;
static unsigned connections;
// Handles of the links that are up (CONNECT success until DISCONNECT), claimed by a plugin or
// not, so bluetooth_manager_disconnect_all() can end every one of them. Under connection_lock.
static uint16_t live_handles[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
static size_t live_count;
// The connection attempt bluetooth_manager_connect() is waiting for. NimBLE runs one connect
// procedure at a time (ble_gap_connect() returns BLE_HS_EALREADY while one is pending), so a
// CONNECT event that does not match it belongs to an earlier, abandoned attempt. Under
// connection_lock.
typedef enum { ATTEMPT_NONE, ATTEMPT_PENDING, ATTEMPT_ABANDONED } attempt_state_t;
static attempt_state_t attempt_state;
static const peer_t* attempt_peer;

static void connection_finished(void) {
    portENTER_CRITICAL(&connection_lock);
    if (connections > 0) --connections;
    portEXIT_CRITICAL(&connection_lock);
}

// connection_lock held.
static void track_handle_locked(uint16_t handle) {
    if (live_count < CONFIG_BT_NIMBLE_MAX_CONNECTIONS) live_handles[live_count++] = handle;
}

// connection_lock held.
static void untrack_handle_locked(uint16_t handle) {
    for (size_t i = 0; i < live_count; i++) {
        if (live_handles[i] == handle) {
            live_handles[i] = live_handles[--live_count];
            return;
        }
    }
}

bool bluetooth_manager_has_connections(void) {
    portENTER_CRITICAL(&connection_lock);
    bool active = connections != 0;
    portEXIT_CRITICAL(&connection_lock);
    return active;
}

static int blecent_gap_event(struct ble_gap_event* event, void* arg);

// Not declared in this IDF version's headers (see the NimBLE examples).
void ble_store_config_init(void);

static void blecent_on_reset(int reason) {
    ESP_LOGE(TAG, "Resetting state; reason=%d", reason);
}

static void blecent_on_sync(void) {
    int rc;

    /* Make sure we have proper identity address set (public preferred) */
    rc = ble_hs_util_ensure_addr(0);
    assert(rc == 0);
}

static void blecent_host_task(void* param) {
    ESP_LOGI(TAG, "BLE Host Task Started");

    /* This function will return only when nimble_port_stop() is executed */
    nimble_port_run();
    nimble_port_freertos_deinit();
}

bool bluetooth_manager_is_running(void) {
    return _running;
}

bool bluetooth_manager_start(void) {
    if (_running) return true;
    size_t free_heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_heap < BLUETOOTH_MIN_FREE_HEAP) {
        ESP_LOGE(
            TAG, "Not enough heap for Bluetooth (%u < %u)", free_heap,
            (unsigned)BLUETOOTH_MIN_FREE_HEAP
        );
        return false;
    }
    bluetooth_manager_init();
    return _running;
}

void bluetooth_manager_init(void) {
    esp_err_t err;

    if (_running) return;
    _ble_connect_sem = xSemaphoreCreateBinary();
    // Nothing from a previous run can still arrive: the host task has ended. deinit stopped only
    // with nothing counted, so a count left now is a link that came up after its check (a late
    // result of an abandoned attempt) and whose DISCONNECT the stop never delivered. Nothing owns
    // that peer any more (it has no driver), so it leaks, as with NO_RESULT. Clear the count, or
    // Bluetooth could never be turned off again. A link whose DISCONNECT did arrive is queued on
    // the plugin task, which ends its count when it frees it: leave the count to it then.
    bool releasing = plugin_driver_release_pending();
    portENTER_CRITICAL(&connection_lock);
    unsigned stale = releasing ? 0 : connections;
    if (!releasing) connections = 0;
    attempt_state = ATTEMPT_NONE;
    attempt_peer = NULL;
    live_count = 0;
    portEXIT_CRITICAL(&connection_lock);
    if (stale != 0) ESP_LOGE(TAG, "Clearing %u connection(s) left from the last run", stale);

    esp_nimble_hci_and_controller_init();
    nimble_port_init();

    ble_hs_cfg.reset_cb = blecent_on_reset;
    ble_hs_cfg.sync_cb = blecent_on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    int rc;

    // rc = peer_init(BLE_MAX_CONNECTRION)

    rc = ble_svc_gap_device_name_set(Config.bt_display_name);

    // Persist bonds in NVS so a plugin that encrypts its link (ble_secure) reconnects to an
    // already-paired device without pairing again. Devices that never pair are unaffected.
    ble_store_config_init();

    if (rc != 0) {
        ESP_LOGE(TAG, "Setting BT Name failed: %d", rc);
    }

    nimble_port_freertos_init(blecent_host_task);
    _running = true;
}

bool bluetooth_manager_deinit(void) {
    if (!_running) return true;

    // A plugin (on the plugin task, or a handler run from the web server) checks that its
    // connection is still up and then calls NimBLE; it can be held up between the two (e.g. on
    // its TX mutex). Stopping NimBLE under it would crash. Once every connection has been
    // released no plugin has a connection left to call NimBLE for, so stop only then.
    portENTER_CRITICAL(&connection_lock);
    unsigned counted = connections;
    size_t live = live_count;
    uint16_t handles[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
    memcpy(handles, live_handles, live * sizeof(handles[0]));
    portEXIT_CRITICAL(&connection_lock);
    if (counted != 0) {
        // Logged so that a leaked count shows up on the serial console.
        ESP_LOGW(
            TAG, "Not stopping Bluetooth: %u connection(s) counted, %u link(s) up", counted,
            (unsigned)live
        );
        for (size_t i = 0; i < live; i++) ESP_LOGW(TAG, "  link up: handle %u", handles[i]);
        return false;
    }

    // Cleared first, so nothing starts a new NimBLE call (connect, plugin GATT procedures) while
    // the stack stops. Nothing here relies on it still being set: the GAP event handler, which
    // runs during the stop, does not check it.
    _running = false;
    int rc = nimble_port_stop();
    if (rc != 0) {
        // Still running: keep the semaphore the connect path waits on.
        ESP_LOGE(TAG, "Nimble port stop failed, rc = %d", rc);
        _running = true;
        return false;
    }

    // No connection was up (checked above), so normally there is nothing left here. Should a
    // driver still be bound to a link whose DISCONNECT never came, hand it to the plugin task;
    // its disconnect handler runs later, after NimBLE is gone, and _running false keeps it from
    // calling into it.
    plugin_driver_bluetooth_stopped();

    nimble_port_deinit();
    esp_nimble_hci_and_controller_deinit();
    vSemaphoreDelete(_ble_connect_sem);
    _ble_connect_sem = NULL;
    return true;
}

/**
 * @brief Converts an address to a string. The returned string is only valid until the next time
 * this function is called.
 *
 * @param address
 * @return const char*
 */
const char* ble_addr_str(uint8_t address[6]) {
    static char addr_str[6 * 2 + 5 + 1];

    sprintf(
        addr_str,
        "%02x:%02x:%02x:%02x:%02x:%02x",
        address[0],
        address[1],
        address[2],
        address[3],
        address[4],
        address[5]
    );

    return addr_str;
}

int bluetooth_manager_connect(peer_t* peer) {
    uint8_t own_addr_type;
    int rc;

    if (!_running) return BLE_HS_ENOTSYNCED;

    rc = bluetooth_manager_stop_scan();
    if (rc != 0) return rc;

    // Only a peer that already has a connection needs disconnecting first. Peers from a scan
    // are BLE_HS_CONN_HANDLE_NONE; disconnecting "handle 0" used to drop the first connected
    // accessory when pairing a second one.
    rc = bluetooth_manager_disconnect(peer);
    if (rc != 0) return rc;

    // Drop a stale signal so only this attempt's outcome is read below.
    xSemaphoreTake(_ble_connect_sem, 0);
    _connect_status = BLE_HS_EUNKNOWN;

    rc = ble_hs_id_infer_auto(0, &own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "Error determining address type; rc=%d", rc);
        return rc;
    }

    portENTER_CRITICAL(&connection_lock);
    ++connections;
    attempt_state = ATTEMPT_PENDING;
    attempt_peer = peer;
    portEXIT_CRITICAL(&connection_lock);
    rc = ble_gap_connect(own_addr_type, &peer->addr, 30000, NULL, blecent_gap_event, (void*)peer);
    if (rc != 0) {
        // No GAP event follows.
        portENTER_CRITICAL(&connection_lock);
        attempt_state = ATTEMPT_NONE;
        attempt_peer = NULL;
        portEXIT_CRITICAL(&connection_lock);
        connection_finished();
        ESP_LOGE(
            TAG,
            "Failed to connect to device; addr_type=%d, address=%s, rc=%d",
            peer->addr.type,
            ble_addr_str(peer->addr.val),
            rc
        );

        return rc;
    }

    // Wait for the outcome. NimBLE reports success or failure (including its own 30 s timeout)
    // through the GAP event handler; the extra margin only guards against a lost event, which
    // used to block the main task forever.
    if (xSemaphoreTake(_ble_connect_sem, pdMS_TO_TICKS(35000)) != pdTRUE) {
        ESP_LOGE(TAG, "No connection result after 35 s; cancelling");
        ble_gap_conn_cancel();
        if (xSemaphoreTake(_ble_connect_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
            // Give up, unless the event came in just now. Whoever changes attempt_state first
            // (here or the GAP handler) accounts for the attempt.
            portENTER_CRITICAL(&connection_lock);
            bool abandoned = attempt_state == ATTEMPT_PENDING;
            if (abandoned) {
                attempt_state = ATTEMPT_ABANDONED;
                if (connections > 0) --connections;
            }
            portEXIT_CRITICAL(&connection_lock);
            if (abandoned) return BLUETOOTH_CONNECT_NO_RESULT;
            // The handler took it: it signals right after deciding (every path for the current
            // attempt does), so this wait is short, and its result is final.
            xSemaphoreTake(_ble_connect_sem, portMAX_DELAY);
        }
    }

    return _connect_status;
}

bool bluetooth_manager_disconnect_all(void) {
    if (!bluetooth_manager_has_connections()) return true;

    // How long to wait. After ble_gap_terminate() a link ends once the peer acknowledges, or at
    // the latest when the link supervision timeout expires without hearing from it (the Link
    // Layer termination procedure times out after the supervision timeout). NimBLE then reports
    // BLE_GAP_EVENT_DISCONNECT and the plugin task releases the connection on its next tick. So
    // wait for the longest supervision timeout among the links (ble_gap_conn_desc
    // .supervision_timeout, in 10 ms units; NimBLE's default for our connections is
    // BLE_GAP_INITIAL_SUPERVISION_TIMEOUT, 0x100 = 2.56 s) plus a margin for that release, and at
    // least the 3 s this used to wait. Capped at 10 s, since a peer may negotiate up to 32 s and
    // this blocks the UI. Only the task watchdog's idle-task check is enabled, which the delay
    // below keeps fed. Running out of time means the stack is misbehaving: callers then leave
    // Bluetooth on (bluetooth_manager_deinit() refuses anyway).
    // Every link that is up, claimed by a plugin or not (e.g. one whose terminate failed after no
    // driver matched it). A connection that is counted but no longer up is already being
    // released on the plugin task. No new link can come up meanwhile: connecting runs on this
    // (main) task.
    portENTER_CRITICAL(&connection_lock);
    size_t count = live_count;
    uint16_t handles[CONFIG_BT_NIMBLE_MAX_CONNECTIONS];
    memcpy(handles, live_handles, count * sizeof(handles[0]));
    portEXIT_CRITICAL(&connection_lock);

    uint32_t longest_ms = 0;
    for (size_t i = 0; i < count; i++) {
        struct ble_gap_conn_desc desc;
        // Current value (a connection parameter update may have changed it since connecting).
        if (ble_gap_conn_find(handles[i], &desc) == 0) {
            uint32_t ms = (uint32_t)desc.supervision_timeout * 10; // 10 ms units
            if (ms > longest_ms) longest_ms = ms;
        }
        // Same reason as bluetooth_manager_disconnect(). Already ending (EALREADY) or gone
        // (ENOTCONN) is fine.
        int rc = ble_gap_terminate(handles[i], BLE_ERR_REM_USER_CONN_TERM);
        if (rc != 0 && rc != BLE_HS_EALREADY && rc != BLE_HS_ENOTCONN) {
            ESP_LOGW(TAG, "Terminating handle %u failed; rc=%d", handles[i], rc);
        }
    }

    uint32_t timeout_ms = longest_ms + BLUETOOTH_DISCONNECT_MARGIN_MS;
    if (timeout_ms < BLUETOOTH_DISCONNECT_MIN_WAIT_MS) timeout_ms = BLUETOOTH_DISCONNECT_MIN_WAIT_MS;
    if (timeout_ms > BLUETOOTH_DISCONNECT_MAX_WAIT_MS) timeout_ms = BLUETOOTH_DISCONNECT_MAX_WAIT_MS;

    // Once no link is up, what is still counted is being released on the plugin task (a plugin's
    // disconnect handler can take a while): allow it a little longer, within the same cap.
    uint32_t releasing_ms = timeout_ms + BLUETOOTH_DISCONNECT_RELEASE_EXTRA_MS;
    if (releasing_ms > BLUETOOTH_DISCONNECT_MAX_WAIT_MS) releasing_ms = BLUETOOTH_DISCONNECT_MAX_WAIT_MS;

    TickType_t start = xTaskGetTickCount();
    while (bluetooth_manager_has_connections()) {
        portENTER_CRITICAL(&connection_lock);
        bool links_up = live_count != 0;
        portEXIT_CRITICAL(&connection_lock);
        uint32_t limit_ms = links_up ? timeout_ms : releasing_ms;
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(limit_ms)) {
            ESP_LOGW(
                TAG, "Accessories still connected after %u ms (%s)", (unsigned)limit_ms,
                links_up ? "link up" : "not released"
            );
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return true;
}

int bluetooth_manager_disconnect(peer_t* peer) {
    int rc;

    if (peer->conn_handle == BLE_HS_CONN_HANDLE_NONE) return 0; // never connected

    ESP_LOGI(TAG, "Disconnecting from Peer: %d", peer->conn_handle);

    // A host may only request a disconnect with reason 0x05, 0x13-0x15, 0x1A, 0x29 or 0x3B; the
    // controller rejects others (0x16 gave "Invalid HCI Command Parameters", error 530).
    rc = ble_gap_terminate(peer->conn_handle, BLE_ERR_REM_USER_CONN_TERM);
    if (rc == BLE_HS_ENOTCONN) rc = 0;

    return rc;
}

void bluetooth_manager_start_advertising(void) {
    int rc = 255;

    // rc = ble_gap_adv_start();

    if (rc != 0) {
        ESP_LOGE(TAG, "ERROR starting advertising; rc=%d", rc);
        return;
    }

    ESP_LOGI(TAG, "Bluetooth now advertising.");
}

void bluetooth_manager_stop_advertising(void) {
    int rc;

    rc = ble_gap_adv_stop();

    if (rc != 0) {
        ESP_LOGE(TAG, "ERROR stopping advertising; rc=%d", rc);
        return;
    }
}

static void blecent_on_disc_complete(const struct peer* peer, int status, void* arg) {

    if (status != 0) {
        /* Service discovery failed.  Terminate the connection. */
        ESP_LOGI(
            TAG,
            "Error: Service discovery failed; status=%d "
            "conn_handle=%d",
            status,
            peer->conn_handle
        );

        ble_gap_terminate(peer->conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }

    /* Service discovery has completed successfully.  Now we have a complete
     * list of services, characteristics, and descriptors that the peer
     * supports.
     */
    ESP_LOGI(
        TAG,
        "Service discovery complete; status=%d "
        "conn_handle=%d",
        status,
        peer->conn_handle
    );

    // Do something with peer?
}

/**
 * @brief Free all discovered services and characteristics for a peer.
 *
 * The svc_node / chr_node linked lists are malloc'd during GATT discovery
 * and must be freed when the connection is torn down.
 */
static void peer_free_discovery(peer_t* peer) {
    struct peer_svc_node* svc = peer->svcs;
    while (svc != NULL) {
        struct peer_chr_node* chr = svc->chrs;
        while (chr != NULL) {
            struct peer_chr_node* next_chr = chr->next;
            free(chr);
            chr = next_chr;
        }
        struct peer_svc_node* next_svc = svc->next;
        free(svc);
        svc = next_svc;
    }
    peer->svcs = NULL;
    peer->disc_svc_next = NULL;
}

void bluetooth_manager_free_peer(peer_t* peer) {
    if (peer == NULL) return;
    ESP_LOGI(TAG, "Cleaning up peer '%s'", peer->name);
    peer_free_discovery(peer);
    free(peer);
    connection_finished();
}

static int blecent_gap_event(struct ble_gap_event* event, void* arg) {
    struct ble_gap_conn_desc desc;
    struct ble_hs_adv_fields fields;
    int rc;

    ESP_LOGI(TAG, "blecent_gap_event(%d)", event->type);

    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        rc = ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data);

        if (rc != 0) {
            return 0;
        }

        if (fields.name_len > 1) {
            ESP_LOGI(TAG, "BLE_GAP_EVENT_DISC: \"%.*s\"", fields.name_len, (char*)fields.name);
            if (_scan_callback != NULL) {

                peer_t peer = { 0 };
                peer.conn_handle = BLE_HS_CONN_HANDLE_NONE; // not connected yet

                memcpy(&peer.addr, &event->disc.addr, sizeof(ble_addr_t));
                size_t copy_len = fields.name_len < sizeof(peer.name) - 1 ? fields.name_len
                                                                          : sizeof(peer.name) - 1;
                memcpy(peer.name, fields.name, copy_len);
                peer.name[copy_len] = '\0';

                _scan_callback(&peer, _scan_arg);
            }
        } else {
            ESP_LOGI(
                TAG,
                "BLE_GAP_EVENT_DISC: Incomplete Name! \"%.*s\"",
                fields.name_len,
                (char*)fields.name
            );
        }

        // Do something with this event...
        return 0;

    case BLE_GAP_EVENT_CONNECT: {
        /* A new connection was established or a connection attempt failed. */
        // Decide, together with the accounting, whether bluetooth_manager_connect() is still
        // waiting for this attempt (see "Accounting" at the top).
        bool up = event->connect.status == 0;
        portENTER_CRITICAL(&connection_lock);
        bool current = attempt_state == ATTEMPT_PENDING && attempt_peer == arg;
        if (current || attempt_peer == arg) {
            attempt_state = ATTEMPT_NONE;
            attempt_peer = NULL;
        }
        if (current) {
            if (!up && connections > 0) --connections;
        } else if (up) {
            ++connections; // abandoned attempt's link: its DISCONNECT decrements
        }
        if (up) track_handle_locked(event->connect.conn_handle);
        portEXIT_CRITICAL(&connection_lock);

        if (!current) {
            // bluetooth_manager_connect() gave up on this attempt and its caller let go of the
            // peer without freeing it (NimBLE could still use it).
            peer_t* peer = (peer_t*)arg;
            ESP_LOGW(
                TAG, "Late result for an abandoned connection attempt; status=%d",
                event->connect.status
            );
            // After an error there is nothing to do; the peer stays allocated as the caller left
            // it (a menu item may still point at it).
            if (!up) return 0;
            // Nobody owns this link: drop it. Its DISCONNECT frees the peer and ends the count;
            // if terminating fails, it stays tracked for bluetooth_manager_disconnect_all().
            if (peer != NULL) {
                peer->conn_handle = event->connect.conn_handle;
                bluetooth_manager_disconnect(peer);
            } else {
                ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
            }
            return 0;
        }

        if (!up) {
            /* Connection attempt failed; resume scanning. */
            ESP_LOGI(TAG, "ERROR: Connection failed; status=%d", event->connect.status);
            // blecent_scan();
            _connect_status = event->connect.status;
            xSemaphoreGive(_ble_connect_sem);
        } else {
            /* Connection successfully established. */
            ESP_LOGI(TAG, "Connection established ");

            rc = ble_gap_conn_find(event->connect.conn_handle, &desc);
            assert(rc == 0);

            peer_t* peer = (peer_t*)arg;
            if (peer == NULL) {
                ESP_LOGE(TAG, "NULL Peer in BLE Event.");
                _connect_status = BLE_HS_EUNKNOWN;
                xSemaphoreGive(_ble_connect_sem);
                return 0;
            }

            peer->conn_handle = event->connect.conn_handle;
            _connect_status = 0;
            xSemaphoreGive(_ble_connect_sem);
        }

        return 0;
    }

    case BLE_GAP_EVENT_DISCONNECT:
        /* Connection terminated (remote or local). */
        ESP_LOGI(TAG, "disconnect; reason=%d", event->disconnect.reason);
        portENTER_CRITICAL(&connection_lock);
        untrack_handle_locked(event->disconnect.conn.conn_handle);
        portEXIT_CRITICAL(&connection_lock);

        {
            peer_t* peer = (peer_t*)arg;
            if (peer != NULL) {
                // NimBLE has already failed every GATT procedure of this connection. The plugin
                // task may still be using the peer and its driver instance, so it runs the
                // plugin's disconnect handler and frees them (bluetooth_manager_free_peer, which
                // also ends the connection count).
                ESP_LOGI(TAG, "Releasing peer '%s'", peer->name);
                plugin_driver_peer_disconnected(peer);
            } else {
                connection_finished();
            }
        }

        return 0;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        ESP_LOGI(TAG, "discovery complete; reason=%d", event->disc_complete.reason);
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        /* Encryption has been enabled or disabled for this connection. */
        ESP_LOGI(TAG, "encryption change event; status=%d ", event->enc_change.status);
        rc = ble_gap_conn_find(event->enc_change.conn_handle, &desc);
        assert(rc == 0);
        // print_conn_desc(&desc);
        plugin_driver_on_enc_change((peer_t*)arg, event->enc_change.status);
#if CONFIG_EXAMPLE_ENCRYPTION
        /*** Go for service discovery after encryption has been successfully enabled ***/
        rc = peer_disc_all(event->connect.conn_handle, blecent_on_disc_complete, NULL);
        if (rc != 0) {
            ESP_LOGI(TAG, "Failed to discover services; rc=%d", rc);
            return 0;
        }
#endif
        return 0;

    case BLE_GAP_EVENT_NOTIFY_RX:
        /* Peer sent us a notification or indication. */
        ESP_LOGI(
            TAG,
            "received %s; conn_handle=%d attr_handle=%d "
            "attr_len=%d",
            event->notify_rx.indication ? "indication" : "notification",
            event->notify_rx.conn_handle,
            event->notify_rx.attr_handle,
            OS_MBUF_PKTLEN(event->notify_rx.om)
        );

        /* Delivered to the driver plugin only if it subscribed (ble_subscribe). */
        plugin_driver_on_notify(
            (peer_t*)arg, event->notify_rx.attr_handle, event->notify_rx.om
        );
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(
            TAG,
            "mtu update event; conn_handle=%d cid=%d mtu=%d",
            event->mtu.conn_handle,
            event->mtu.channel_id,
            event->mtu.value
        );
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        /* We already have a bond with the peer, but it is attempting to
         * establish a new secure link.  This app sacrifices security for
         * convenience: just throw away the old bond and accept the new link.
         */

        /* Delete the old bond. */
        rc = ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc);
        assert(rc == 0);
        ble_store_util_delete_peer(&desc.peer_id_addr);

        /* Return BLE_GAP_REPEAT_PAIRING_RETRY to indicate that the host should
         * continue with the pairing operation.
         */
        return BLE_GAP_REPEAT_PAIRING_RETRY;

#if CONFIG_EXAMPLE_EXTENDED_ADV
    case BLE_GAP_EVENT_EXT_DISC:
        /* An advertisment report was received during GAP discovery. */
        ext_print_adv_report(&event->disc);

        blecent_connect_if_interesting(&event->disc);
        return 0;
#endif

    default: return 0;
    }
}

void bluetooth_manager_start_scan(bluetooth_manager_scan_callback_t on_result, void* arg) {
    uint8_t own_addr_type;
    struct ble_gap_disc_params disc_params;
    int rc;

    _scan_callback = on_result;
    _scan_arg = arg;

    /* Figure out address to use while advertising (no privacy for now) */
    rc = ble_hs_id_infer_auto(0, &own_addr_type);

    if (rc != 0) {
        ESP_LOGI(TAG, "TAG determining address type; rc=%d", rc);
        return;
    }

    /* Tell the controller to filter duplicates; we don't want to process
     * repeated advertisements from the same device.
     */
    disc_params.filter_duplicates = 1;

    /**
     * Perform a passive scan.  I.e., don't send follow-up scan requests to
     * each advertiser.
     */
    disc_params.passive = 1;

    /* Use defaults for the rest of the parameters. */
    disc_params.itvl = 0;
    disc_params.window = 0;
    disc_params.filter_policy = 0;
    disc_params.limited = 0;

    rc = ble_gap_disc(own_addr_type, BLE_HS_FOREVER, &disc_params, blecent_gap_event, NULL);

    if (rc != 0) {
        ESP_LOGI(TAG, "ERROR initiating GAP discovery procedure; rc=%d", rc);
    }
}

int bluetooth_manager_stop_scan(void) {
    int rc;

    rc = ble_gap_disc_cancel();
    if (rc == BLE_HS_EALREADY) rc = 0;

    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to stop scan; rc=%d", rc);
        return rc;
    }

    return rc;
}

static int discover_chr_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error* error,
    const struct ble_gatt_chr* chr,
    void* arg
) {
    peer_t* peer = (peer_t*)arg;
    struct peer_svc_node* svc_node = peer->disc_svc_next;

    if (error->status == 0) {
        char buffer[100];
        ESP_LOGI(TAG, "Found characteristic: %s", ble_uuid_to_str(&chr->uuid.u, buffer));
        struct peer_chr_node* node = (struct peer_chr_node*)malloc(sizeof(struct peer_chr_node));

        if (node != NULL) {
            node->chr = *chr;
            node->next = svc_node->chrs;
            svc_node->chrs = node;
        }
    } else if (error->status == BLE_HS_EDONE) {
        svc_node = svc_node->next;
        peer->disc_svc_next = svc_node;

        if (svc_node != NULL) {
            peer->disc_svc_rc = ble_gattc_disc_all_chrs(
                peer->conn_handle,
                svc_node->svc.start_handle,
                svc_node->svc.end_handle,
                discover_chr_cb,
                peer
            );
        } else {
            xSemaphoreGive(peer->discover_sem);
        }
    } else {
        ESP_LOGE(TAG, "chr discovery error: %d", error->status);
        peer->disc_svc_rc = error->status;
        xSemaphoreGive(peer->discover_sem);
    }

    return peer->disc_svc_rc;
}

static int discover_svc_cb(
    uint16_t conn_handle,
    const struct ble_gatt_error* error,
    const struct ble_gatt_svc* service,
    void* arg
) {
    peer_t* peer = (peer_t*)arg;
    assert(peer && peer->conn_handle == conn_handle);

    if (error->status == 0) {
        char buffer[100];
        ESP_LOGI(TAG, "Found service: %s", ble_uuid_to_str(&service->uuid.u, buffer));
        struct peer_svc_node* node = (struct peer_svc_node*)malloc(sizeof(struct peer_svc_node));

        if (node != NULL) {
            node->chrs = NULL;
            node->next = peer->svcs;
            node->svc = *service;
            peer->svcs = node;
        }
    } else if (error->status == BLE_HS_EDONE) {
        struct peer_svc_node* node = peer->svcs;
        peer->disc_svc_next = node;

        peer->disc_svc_rc = ble_gattc_disc_all_chrs(
            peer->conn_handle, node->svc.start_handle, node->svc.end_handle, discover_chr_cb, peer
        );
    } else {
        ESP_LOGE(TAG, "svc discovery error: %d", error->status);
        peer->disc_svc_rc = error->status;
        xSemaphoreGive(peer->discover_sem);
    }

    return peer->disc_svc_rc;
}

int bluetooth_manager_discover_all(peer_t* peer) {
    peer->discover_sem = xSemaphoreCreateBinary();
    int rc;

    rc = ble_gattc_disc_all_svcs(peer->conn_handle, discover_svc_cb, peer);

    if (rc == 0) {
        if (xSemaphoreTake(peer->discover_sem, portMAX_DELAY)) {
            rc = peer->disc_svc_rc;
            ESP_LOGI(TAG, "Discovery Complete.");
        }
    } else {
        ESP_LOGE(TAG, "Error initializing discovery: %d", rc);
    }

    vSemaphoreDelete(peer->discover_sem);
    return rc;
}