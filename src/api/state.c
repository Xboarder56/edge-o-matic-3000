/**
 * Remote-control WebSocket commands added in 2.1.0-rc.5: device state snapshot, denial counter
 * reset, control lock, plugin listing and plugin remote events, and bound Bluetooth devices.
 */
#include "api/index.h"
#include "calibration.h"
#include "config.h"
#include "data_logger.h"
#include "drivers/plugin_driver.h"
#include "eom-hal.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "system/action_manager.h"
#include "system/diagnostics.h"
#include "system/websocket_handler.h"
#include "ui/control_lock.h"
#include "util/wall_clock.h"
#include "version.h"
#include "wifi_manager.h"
#include <ctype.h>
#include <string.h>
#include <time.h>

static const char* TAG = "api/state";

// Owned by the stats page, which counts denials while any page is open.
extern uint16_t edging_stats_page_get_denial_count(void);
extern void edging_stats_page_reset_denial_count(void);

// Plugins opt in to remote triggering by naming a handler with this prefix.
#define REMOTE_EVENT_PREFIX "remote_"
#define REMOTE_EVENT_NAME_MAX 24

/**
 * {"getState": {}}: one snapshot of everything a client needs to resync after connecting.
 * {"getState": {"resetControlGap": true}}: the same, then controlGapMaxMs starts afresh (the
 * reply has the values from before), so that one session can be measured on its own.
 */
static command_err_t cmd_get_state(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON_AddStringToObject(response, "runMode", orgasm_control_get_output_mode_str());
    cJSON_AddNumberToObject(response, "mode", orgasm_control_get_output_mode());
    cJSON_AddNumberToObject(response, "motor", eom_hal_get_motor_speed());
    cJSON_AddNumberToObject(response, "motorMax", Config.motor_max_speed);
    cJSON_AddNumberToObject(response, "arousal", orgasm_control_get_arousal());
    cJSON_AddNumberToObject(response, "threshold", orgasm_control_get_arousal_threshold());
    cJSON_AddNumberToObject(response, "pressure", orgasm_control_get_last_pressure());
    cJSON_AddNumberToObject(response, "denials", edging_stats_page_get_denial_count());
    cJSON_AddBoolToObject(response, "pluginControl", orgasm_control_is_plugin_control());
    // A stop from a client holds: plugins cannot take the motor until a user action (2.1.1-dev.15).
    cJSON_AddBoolToObject(response, "stopLatched", orgasm_control_stop_latched());
    cJSON_AddBoolToObject(response, "recording", data_logger_is_recording());
    // Rows the open (or last) recording lost because the card fell behind (2.1.1).
    cJSON_AddNumberToObject(response, "recordingDropped", data_logger_get_dropped());
    // Least free stack of the recording writer since power-on, bytes; 0 before the first (2.1.1).
    cJSON_AddNumberToObject(
        response, "recordingWriterStackMin", data_logger_get_writer_stack_min()
    );
    // An SD card was mounted at power-on (a card taken out later is not noticed) (2.1.1-dev.15).
    cJSON_AddBoolToObject(response, "sdCard", eom_hal_get_sd_size_bytes() > 0);
    // The open recording file (also while a stopped one is still being saved) and how long the
    // running one has been recording; null when there is none (2.1.1-dev.15).
    char recording_name[48];
    uint32_t elapsed_ms;
    if (data_logger_get_recording_name(recording_name, sizeof(recording_name))) {
        cJSON_AddStringToObject(response, "recordingName", recording_name);
    } else {
        cJSON_AddNullToObject(response, "recordingName");
    }
    if (data_logger_get_recording_elapsed_ms(&elapsed_ms)) {
        cJSON_AddNumberToObject(response, "recordingElapsedMs", elapsed_ms);
    } else {
        cJSON_AddNullToObject(response, "recordingElapsedMs");
    }
    // The clock: set at all (by a time server or setTime), and by a time server (SNTP).
    cJSON_AddBoolToObject(response, "timeValid", wall_clock_epoch_valid((int64_t)time(NULL)));
    cJSON_AddBoolToObject(response, "timeSynced", wifi_manager_time_synced());

    cJSON* lock = cJSON_AddObjectToObject(response, "lock");
    cJSON_AddBoolToObject(lock, "locked", control_lock_is_locked());
    cJSON_AddStringToObject(lock, "reason", control_lock_get_reason());

    cJSON* detect = cJSON_AddObjectToObject(response, "detection");
    cJSON_AddBoolToObject(detect, "armed", Config.od_detection_armed);
    cJSON_AddStringToObject(detect, "state", orgasm_detection_get_state_str());

    // The last completed Calibrate since power-on, if there was one.
    calibration_summary_t calibration;
    if (calibration_get_summary(&calibration)) {
        cJSON* cal = cJSON_AddObjectToObject(response, "calibration");
        cJSON_AddNumberToObject(cal, "rest", calibration.rest);
        cJSON_AddNumberToObject(cal, "noise", calibration.noise);
        cJSON_AddNumberToObject(cal, "squeeze", calibration.squeeze);
        if (calibration.pickup >= 0) cJSON_AddNumberToObject(cal, "pickup", calibration.pickup);
        cJSON_AddNumberToObject(cal, "suggested", calibration.suggested);
        cJSON_AddBoolToObject(cal, "applied", calibration.applied);
    }

    cJSON_AddBoolToObject(response, "wifiOn", Config.wifi_on);
    cJSON_AddBoolToObject(response, "btOn", Config.bt_on);
    cJSON_AddNumberToObject(
        response, "freeHeap", heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
    );
    // Health (2.1.1-dev.15): the least free heap since power-on, the largest block one allocation
    // can get (the heap walks its free list for it, under its lock, for some microseconds), the
    // Wi-Fi signal (null unless connected) and why the device last started.
    cJSON_AddNumberToObject(
        response,
        "minFreeHeap",
        heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
    );
    cJSON_AddNumberToObject(
        response,
        "largestFreeBlock",
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
    );
    if (wifi_manager_get_status() == WIFI_MANAGER_CONNECTED) {
        int8_t rssi = wifi_manager_get_rssi();
        // -1 is wifi_manager_get_rssi()'s answer when the link has just dropped.
        if (rssi < 0 && rssi != -1) {
            cJSON_AddNumberToObject(response, "wifiRssi", rssi);
        } else {
            cJSON_AddNullToObject(response, "wifiRssi");
        }
    } else {
        cJSON_AddNullToObject(response, "wifiRssi");
    }
    cJSON_AddStringToObject(response, "resetReason", diagnostics_reset_reason());
    // The longest pause of the control loop since its first step (2.1.1-dev.15).
    uint32_t gap_ms, gap_at_ms;
    diagnostics_control_gap(&gap_ms, &gap_at_ms);
    cJSON_AddNumberToObject(response, "controlGapMaxMs", gap_ms);
    cJSON_AddNumberToObject(response, "controlGapMaxAt", gap_at_ms);
    // The least free stack since power-on, bytes, per task; null for one not started.
    int32_t main_free, plugin_free, httpd_free;
    diagnostics_stacks(&main_free, &plugin_free, &httpd_free);
    cJSON* stacks = cJSON_AddObjectToObject(response, "stacks");
    if (stacks != NULL) {
        const int32_t values[] = { main_free, plugin_free, httpd_free };
        static const char* const names[] = { "main", "plugin", "httpd" };
        for (size_t i = 0; i < 3; i++) {
            if (values[i] < 0) {
                cJSON_AddNullToObject(stacks, names[i]);
            } else {
                cJSON_AddNumberToObject(stacks, names[i], values[i]);
            }
        }
    }
    if (cJSON_IsObject(command) && cJSON_IsTrue(cJSON_GetObjectItem(command, "resetControlGap"))) {
        diagnostics_control_gap_reset();
    }
    // Readings this connection missed because it or the device could not keep up (2.1.1).
    if (client != NULL) cJSON_AddNumberToObject(response, "readingsDropped", client->readings_dropped);
    cJSON_AddNumberToObject(response, "readingsSkipped", websocket_readings_skipped());
    // Who else is here (2.1.1, feature clientList): WebSocket connections, and readings subscribers.
    cJSON_AddNumberToObject(response, "clients", websocket_client_count());
    cJSON_AddNumberToObject(response, "readingsSubscribers", websocket_readings_subscriber_count());
    cJSON_AddStringToObject(response, "fwVersion", EOM_VERSION);
    cJSON_AddNumberToObject(response, "millis", esp_timer_get_time() / 1000);
    return CMD_OK;
}

static const websocket_command_t cmd_get_state_s = {
    .command = "getState",
    .func = &cmd_get_state,
};

/**
 * {"clientList": {}} -> {"clientList": {"clients": [{"id", "you", "ip", "port", "connectedMs",
 * "readingsHz", "events", "readingsDropped", "lastCommandAgoMs"}]}}: every WebSocket connection.
 */
static command_err_t cmd_client_list(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (client == NULL) return CMD_NOT_FOUND;

    cJSON* clients = cJSON_AddArrayToObject(response, "clients");
    if (clients == NULL || !websocket_add_client_list(clients, client)) {
        cJSON_DeleteItemFromObject(response, "clients");
        websocket_add_error(response, "Out of memory", "no_memory");
        return CMD_FAIL;
    }
    return CMD_OK;
}

static const websocket_command_t cmd_client_list_s = {
    .command = "clientList",
    .func = &cmd_client_list,
};

/**
 * {"resetDenials": {}}: same as "Reset Denial Count" on the device.
 */
static command_err_t
cmd_reset_denials(cJSON* command, cJSON* response, websocket_client_t* client) {
    edging_stats_page_reset_denial_count();
    cJSON_AddNumberToObject(response, "denials", edging_stats_page_get_denial_count());
    return CMD_OK;
}

static const websocket_command_t cmd_reset_denials_s = {
    .command = "resetDenials",
    .func = &cmd_reset_denials,
};

/**
 * {"setLock": {"locked": true, "reason": "Session running"}} or {"setLock": {"locked": false}}.
 * Locks the device buttons and encoder. Holding BACK+OK for 5 seconds always unlocks.
 */
static command_err_t cmd_set_lock(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (!cJSON_IsObject(command)) return CMD_ARG_ERR;

    cJSON* locked = cJSON_GetObjectItem(command, "locked");
    if (!cJSON_IsBool(locked)) return CMD_ARG_ERR;

    if (cJSON_IsTrue(locked)) {
        cJSON* reason = cJSON_GetObjectItem(command, "reason");
        const char* reason_str =
            (cJSON_IsString(reason) && reason->valuestring) ? reason->valuestring : "Remote lock";
        control_lock_engage(reason_str);
    } else {
        control_lock_release();
    }

    cJSON_AddBoolToObject(response, "locked", control_lock_is_locked());
    cJSON_AddStringToObject(response, "reason", control_lock_get_reason());
    return CMD_OK;
}

static const websocket_command_t cmd_set_lock_s = {
    .command = "setLock",
    .func = &cmd_set_lock,
};

/**
 * {"pluginList": {}}: loaded plugins.
 */
static command_err_t cmd_plugin_list(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* plugins = cJSON_AddArrayToObject(response, "plugins");
    size_t count = action_manager_get_plugin_count();

    for (size_t i = 0; i < count; i++) {
        mta_plugin_t* plugin = action_manager_get_plugin(i);
        if (plugin == NULL) continue;

        const char* name = mta_plugin_get_name(plugin);
        const char* display = mta_plugin_get_display_name(plugin);
        const char* type = mta_plugin_get_type(plugin);
        const char* description = mta_plugin_get_description(plugin);

        cJSON* entry = cJSON_CreateObject();
        if (entry == NULL) return CMD_FAIL;
        cJSON_AddStringToObject(entry, "name", name ? name : "");
        cJSON_AddStringToObject(entry, "displayName", display ? display : (name ? name : ""));
        cJSON_AddStringToObject(entry, "type", type ? type : "");
        cJSON_AddStringToObject(entry, "description", description ? description : "");
        cJSON_AddItemToArray(plugins, entry);
    }

    // The start-up guard's plugin, if it kept one from loading at this boot.
    const char* reason = NULL;
    bool turned_off = false;
    const char* skipped = action_manager_get_skipped_plugin(&reason, &turned_off);
    if (skipped != NULL) {
        cJSON* list = cJSON_AddArrayToObject(response, "skipped");
        cJSON* entry = cJSON_CreateObject();
        if (list == NULL || entry == NULL) {
            cJSON_Delete(entry);
            return CMD_FAIL;
        }
        cJSON_AddStringToObject(entry, "path", skipped + strlen(eom_hal_get_sd_mount_point()));
        cJSON_AddStringToObject(entry, "reason", reason);
        cJSON_AddBoolToObject(entry, "turnedOff", turned_off);
        cJSON_AddItemToArray(list, entry);
    }

    return CMD_OK;
}

static const websocket_command_t cmd_plugin_list_s = {
    .command = "pluginList",
    .func = &cmd_plugin_list,
};

/**
 * {"mark": N}, {"mark": {"id": N}} or {"mark": true}: write mark N (1 to 9, default 1) into the
 * running SD-card recording. Replies {"id": N, "recording": bool}; with no recording open nothing
 * is written and recording is false. Subscribers to streamEvents get a "mark" event either way.
 */
static command_err_t cmd_mark(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* id_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "id") : command;
    int id = 1;

    if (cJSON_IsNumber(id_item)) {
        double value = id_item->valuedouble;
        if (!(value >= 1 && value <= 9) || value != (double)(int)value) return CMD_ARG_ERR;
        id = (int)value;
    } else if (cJSON_IsObject(command) ? id_item != NULL
                                       : !(cJSON_IsTrue(command) || cJSON_IsNull(command))) {
        // An "id" that is not a number, or a bare value that is neither a number, true nor null.
        return CMD_ARG_ERR;
    }

    cJSON_AddNumberToObject(response, "id", id);
    cJSON_AddBoolToObject(response, "recording", data_logger_mark((uint8_t)id));
    return CMD_OK;
}

static const websocket_command_t cmd_mark_s = {
    .command = "mark",
    .func = &cmd_mark,
};

// The control task carries a request out at its next step, within a control step. A start then
// waits for the writer to open the file, a stop for it to save, up to 1 s of this.
#define RECORDING_REQUEST_TIMEOUT_MS 3000

/**
 * {"recordingStart": {}} and {"recordingStop": {}}: start or stop the SD-card recording, like
 * "Start Recording" and "Stop Recording" in the Edging Menu but without a message on the screen.
 * Replies {"recording": bool} and the recording's "name": the one now open after a start, the one
 * closed by a stop. Starting while recording, or stopping while not, changes nothing. A stop that
 * closed a recording adds "dropped" and "writerStackFree" once its writer has saved, or else
 * "saving": true. A start whose writer has not opened the file yet (a slow card) has
 * "starting": true and no name.
 */
static command_err_t recording_request(bool start, cJSON* response) {
    data_logger_reply_t reply;
    data_logger_result_t result =
        data_logger_request(start, RECORDING_REQUEST_TIMEOUT_MS, &reply);

    // A failed open ends the recording at the control task's next step, maybe after this.
    cJSON_AddBoolToObject(
        response, "recording", data_logger_is_recording() && result != DATA_LOGGER_OPEN_FAILED
    );
    if (reply.name[0] != '\0') cJSON_AddStringToObject(response, "name", reply.name);
    if (reply.starting) cJSON_AddBoolToObject(response, "starting", true);
    if (reply.closed && reply.saving) {
        cJSON_AddBoolToObject(response, "saving", true);
    } else if (reply.closed) {
        // About the recording just closed, now that its writer has ended.
        cJSON_AddNumberToObject(response, "dropped", reply.dropped);
        cJSON_AddNumberToObject(response, "writerStackFree", reply.writer_stack_free);
    }

    switch (result) {
    case DATA_LOGGER_OK: return CMD_OK;
    case DATA_LOGGER_NO_SD: websocket_add_error(response, "No SD card", "no_sd"); break;
    case DATA_LOGGER_OPEN_FAILED:
        websocket_add_error(response, "Cannot open a recording file", "open_failed");
        break;
    case DATA_LOGGER_SAVE_FAILED:
        websocket_add_error(response, "The recording could not be saved completely", "save_failed");
        break;
    case DATA_LOGGER_SAVING:
        websocket_add_error(
            response, "The last recording is still being saved; try again shortly", "saving"
        );
        break;
    case DATA_LOGGER_TIMEOUT:
        websocket_add_error(
            response, "The device did not get to the request in time; it is not carried out",
            "timeout"
        );
        break;
    }
    return CMD_FAIL;
}

static command_err_t
cmd_recording_start(cJSON* command, cJSON* response, websocket_client_t* client) {
    return recording_request(true, response);
}

static const websocket_command_t cmd_recording_start_s = {
    .command = "recordingStart",
    .func = &cmd_recording_start,
};

static command_err_t
cmd_recording_stop(cJSON* command, cJSON* response, websocket_client_t* client) {
    return recording_request(false, response);
}

static const websocket_command_t cmd_recording_stop_s = {
    .command = "recordingStop",
    .func = &cmd_recording_stop,
};

static bool _valid_event_suffix(const char* s) {
    size_t len = strlen(s);
    if (len == 0 || len > REMOTE_EVENT_NAME_MAX) return false;
    for (size_t i = 0; i < len; i++) {
        if (!(islower((unsigned char)s[i]) || isdigit((unsigned char)s[i]) || s[i] == '_')) {
            return false;
        }
    }
    return true;
}

/**
 * {"pluginEvent": {"plugin": "smart-lock", "event": "release", "value": 0}} runs the plugin's
 * "remote_release" handler. Only handlers named remote_* can be triggered, so a plugin decides
 * what is remotely callable. Feature plugins only (not ble_driver plugins).
 */
static command_err_t
cmd_plugin_event(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (!cJSON_IsObject(command)) return CMD_ARG_ERR;

    cJSON* plugin_name = cJSON_GetObjectItem(command, "plugin");
    cJSON* event = cJSON_GetObjectItem(command, "event");
    cJSON* value = cJSON_GetObjectItem(command, "value");

    if (!cJSON_IsString(plugin_name) || !cJSON_IsString(event) || event->valuestring == NULL ||
        !_valid_event_suffix(event->valuestring)) {
        return CMD_ARG_ERR;
    }

    char handler[sizeof(REMOTE_EVENT_PREFIX) + REMOTE_EVENT_NAME_MAX];
    snprintf(handler, sizeof(handler), REMOTE_EVENT_PREFIX "%s", event->valuestring);

    cJSON_AddStringToObject(response, "plugin", plugin_name->valuestring);
    cJSON_AddStringToObject(response, "event", handler);

    mta_plugin_t* plugin = action_manager_find_plugin(plugin_name->valuestring);
    if (plugin == NULL) {
        cJSON_AddStringToObject(response, "error", "plugin not loaded");
        return CMD_ARG_ERR;
    }

    int arg = cJSON_IsNumber(value) ? value->valueint : 0;
    int rc = action_manager_invoke_plugin_event(plugin, handler, arg);
    ESP_LOGI(TAG, "pluginEvent %s.%s(%d) => %d", plugin_name->valuestring, handler, arg, rc);

    if (rc == -2) {
        cJSON_AddStringToObject(response, "error", "driver plugins cannot take remote events");
        return CMD_ARG_ERR;
    } else if (rc == -1) {
        cJSON_AddStringToObject(response, "error", "plugin has no handler for this event");
        return CMD_ARG_ERR;
    }

    cJSON_AddBoolToObject(response, "handled", true);
    cJSON_AddNumberToObject(response, "status", rc);
    return rc == 0 ? CMD_OK : CMD_FAIL;
}

static const websocket_command_t cmd_plugin_event_s = {
    .command = "pluginEvent",
    .func = &cmd_plugin_event,
};

/**
 * {"getDevices": {}}: Bluetooth devices currently bound to a driver plugin.
 */
static command_err_t cmd_get_devices(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* devices = cJSON_AddArrayToObject(response, "devices");
    plugin_driver_list_devices(devices);
    return CMD_OK;
}

static const websocket_command_t cmd_get_devices_s = {
    .command = "getDevices",
    .func = &cmd_get_devices,
};

void api_register_state(void) {
    websocket_register_command(&cmd_get_state_s);
    websocket_register_command(&cmd_client_list_s);
    websocket_register_command(&cmd_reset_denials_s);
    websocket_register_command(&cmd_mark_s);
    websocket_register_command(&cmd_recording_start_s);
    websocket_register_command(&cmd_recording_stop_s);
    websocket_register_command(&cmd_set_lock_s);
    websocket_register_command(&cmd_plugin_list_s);
    websocket_register_command(&cmd_plugin_event_s);
    websocket_register_command(&cmd_get_devices_s);
}
