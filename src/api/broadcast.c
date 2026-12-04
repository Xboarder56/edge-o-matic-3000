#include "api/broadcast.h"
#include "cJSON.h"
#include "config_defs.h"
#include "eom-hal.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "system/event_manager.h"
#include "system/websocket_handler.h"
#include "wifi_manager.h"
#include <ctype.h>
#include <esp_timer.h>
#include <string.h>

// Denials counted since boot (or since "Reset Denial Count"), as shown on the device screen.
extern uint16_t edging_stats_page_get_denial_count(void);

void api_broadcast_config(void) {
    cJSON* payload = cJSON_CreateObject();
    cJSON* root = cJSON_AddObjectToObject(payload, "configList");

    config_to_json(root, &Config);

    websocket_broadcast(payload, WS_BROADCAST_SYSTEM);
    cJSON_Delete(payload);
}

void api_broadcast_readings(void) {
    cJSON* payload = cJSON_CreateObject();
    cJSON* root = cJSON_AddObjectToObject(payload, "readings");

    cJSON_AddNumberToObject(root, "pressure", orgasm_control_get_last_pressure());
    cJSON_AddNumberToObject(root, "pavg", orgasm_control_get_average_pressure());
    cJSON_AddNumberToObject(root, "motor", eom_hal_get_motor_speed());
    cJSON_AddNumberToObject(root, "arousal", orgasm_control_get_arousal());
    cJSON_AddNumberToObject(root, "denials", edging_stats_page_get_denial_count());
    cJSON_AddNumberToObject(root, "millis", esp_timer_get_time() / 1000);

    // Everything around this is deprecated and should be moved into its own broadcast.
    cJSON_AddStringToObject(root, "runMode", orgasm_control_get_output_mode_str());

    // Orgasm detection state
    cJSON_AddStringToObject(root, "detectState", orgasm_detection_get_state_str());
    cJSON_AddNumberToObject(root, "detectBaseline", orgasm_detection_get_baseline());
    cJSON_AddNumberToObject(root, "detectPeakCount", orgasm_detection_get_peak_count());
    cJSON_AddNumberToObject(root, "detectSustainedMs", orgasm_detection_get_sustained_ms());
    cJSON_AddNumberToObject(root, "detectLastIntervalMs", orgasm_detection_get_last_interval_ms());

    // The rest of what a recording row holds, and which control sample this is (2.1.1). The
    // sample's number, time, limit, low point and control state are one snapshot.
    orgasm_control_sample_info_t sample;
    orgasm_control_get_sample_info(&sample);
    cJSON_AddNumberToObject(root, "threshold", sample.threshold);
    cJSON_AddStringToObject(root, "detectMode", orgasm_detection_last_was_rhythmic() ? "R" : "S");
    cJSON_AddNumberToObject(root, "seq", sample.seq);
    cJSON_AddNumberToObject(root, "sampleMs", sample.sample_ms);
    cJSON_AddStringToObject(root, "ctl", sample.ctl);
    cJSON_AddNumberToObject(root, "ctlLeftMs", sample.ctl_left_ms);
    cJSON_AddNumberToObject(root, "trough", sample.trough);

    websocket_broadcast(payload, WS_BROADCAST_READINGS);
    cJSON_Delete(payload);
}

void api_add_storage_status(cJSON* root) {
    long long size = eom_hal_get_sd_size_bytes();
    if (size < 0) size = 0;

    // size in MB as documented; sizeBytes added for exact values.
    cJSON_AddNumberToObject(root, "size", (double)(size / 1000000LL));
    cJSON_AddNumberToObject(root, "sizeBytes", (double)size);
    cJSON_AddStringToObject(root, "type", "");
}

void api_broadcast_storage_status(void) {
    cJSON* payload = cJSON_CreateObject();
    cJSON* root = cJSON_AddObjectToObject(payload, "sdStatus");
    api_add_storage_status(root);

    websocket_broadcast(payload, WS_BROADCAST_SYSTEM);
    cJSON_Delete(payload);
}

void api_add_network_status(cJSON* root) {
    bool connected = wifi_manager_get_status() == WIFI_MANAGER_CONNECTED;

    cJSON_AddStringToObject(root, "ssid", Config.wifi_ssid);
    // ip "" and rssi -1 when not connected (the values every earlier version always sent).
    cJSON_AddStringToObject(root, "ip", connected ? wifi_manager_get_local_ip() : "");
    cJSON_AddNumberToObject(root, "rssi", connected ? wifi_manager_get_rssi() : -1);
    cJSON_AddBoolToObject(root, "connected", connected);
}

void api_broadcast_network_status(void) {
    cJSON* payload = cJSON_CreateObject();
    cJSON* root = cJSON_AddObjectToObject(payload, "wifiStatus");
    api_add_network_status(root);

    websocket_broadcast(payload, WS_BROADCAST_SYSTEM);
    cJSON_Delete(payload);
}

/**
 * Event names on the wire match the plugin event names: "EVT_ORGASM_DENIAL" -> "orgasm_denial".
 */
static void _on_device_event(
    const char* event, EVENT_HANDLER_ARG_TYPE event_arg_ptr, int event_arg_int,
    EVENT_HANDLER_ARG_TYPE handler_arg
) {
    char name[32];
    size_t i = 0;
    const char* src = strncmp(event, "EVT_", 4) ? event : event + 4;

    for (; src[i] != '\0' && i < sizeof(name) - 1; i++) {
        name[i] = tolower((unsigned char)src[i]);
    }
    name[i] = '\0';

    cJSON* payload = cJSON_CreateObject();
    cJSON* root = cJSON_AddObjectToObject(payload, "event");
    cJSON_AddStringToObject(root, "name", name);
    cJSON_AddNumberToObject(root, "value", event_arg_int);
    cJSON_AddNumberToObject(root, "millis", esp_timer_get_time() / 1000);

    if (!strcmp(event, EVT_MODE_SET)) {
        cJSON_AddStringToObject(root, "runMode", orgasm_control_get_output_mode_str());
    } else if (!strcmp(event, EVT_ORGASM_DENIAL)) {
        // Set only while the control loop dispatches its denial, which is when this runs.
        const char* reason = orgasm_control_get_denial_reason();
        if (reason != NULL) cJSON_AddStringToObject(root, "reason", reason);
    } else if (!strcmp(event, EVT_LOCK_CHANGED)) {
        cJSON_AddBoolToObject(root, "locked", event_arg_int != 0);
        cJSON_AddStringToObject(root, "reason", event_arg_ptr ? (const char*)event_arg_ptr : "");
    }

    websocket_broadcast(payload, WS_BROADCAST_EVENTS);
    cJSON_Delete(payload);
}

void api_broadcast_events_init(void) {
    event_manager_register_handler(EVT_ORGASM_DENIAL, _on_device_event, NULL);
    event_manager_register_handler(EVT_ORGASM_PERMIT, _on_device_event, NULL);
    event_manager_register_handler(EVT_ORGASM_START, _on_device_event, NULL);
    event_manager_register_handler(EVT_EDGE_START, _on_device_event, NULL);
    event_manager_register_handler(EVT_LOCK_CHANGED, _on_device_event, NULL);
    event_manager_register_handler(EVT_CONFIG_CHANGED, _on_device_event, NULL);
    event_manager_register_handler(EVT_MODE_SET, _on_device_event, NULL);
}

/**
 * device_connect / device_disconnect go straight to WebSocket clients, not through the event
 * manager: they fire from inside driver connect/release (main and plugin tasks), and plugin
 * handlers must not be re-entered from there.
 */
void api_broadcast_device_event(const char* name, const char* plugin, bool connected) {
    cJSON* payload = cJSON_CreateObject();
    if (payload == NULL) return;
    cJSON* root = cJSON_AddObjectToObject(payload, "event");
    cJSON_AddStringToObject(root, "name", connected ? "device_connect" : "device_disconnect");
    cJSON_AddNumberToObject(root, "value", connected ? 1 : 0);
    cJSON_AddNumberToObject(root, "millis", esp_timer_get_time() / 1000);
    cJSON_AddStringToObject(root, "device", name ? name : "");
    cJSON_AddStringToObject(root, "plugin", plugin ? plugin : "");

    websocket_broadcast(payload, WS_BROADCAST_EVENTS);
    cJSON_Delete(payload);
}

/**
 * Marks (data_logger_mark) also go straight to WebSocket clients: they annotate recordings and are
 * not a device event for plugins to act on. Called from the main task (knob) and the httpd task
 * ("mark" command).
 */
void api_broadcast_mark(int id, bool recording) {
    cJSON* payload = cJSON_CreateObject();
    if (payload == NULL) return;
    cJSON* root = cJSON_AddObjectToObject(payload, "event");
    cJSON_AddStringToObject(root, "name", "mark");
    cJSON_AddNumberToObject(root, "value", id);
    cJSON_AddNumberToObject(root, "millis", esp_timer_get_time() / 1000);
    cJSON_AddBoolToObject(root, "recording", recording);

    websocket_broadcast(payload, WS_BROADCAST_EVENTS);
    cJSON_Delete(payload);
}

/**
 * Straight to WebSocket clients as well: a file arriving on the card is nothing for plugins to
 * act on. Called from the httpd task.
 */
void api_broadcast_plugin_installed(const char* plugin, const char* version, uint32_t size) {
    cJSON* payload = cJSON_CreateObject();
    if (payload == NULL) return;
    cJSON* root = cJSON_AddObjectToObject(payload, "event");
    cJSON_AddStringToObject(root, "name", "plugin_installed");
    cJSON_AddNumberToObject(root, "value", size);
    cJSON_AddNumberToObject(root, "millis", esp_timer_get_time() / 1000);
    cJSON_AddStringToObject(root, "plugin", plugin);
    cJSON_AddStringToObject(root, "version", version);

    websocket_broadcast(payload, WS_BROADCAST_EVENTS);
    cJSON_Delete(payload);
}
