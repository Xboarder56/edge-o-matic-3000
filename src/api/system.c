#include "api/broadcast.h"
#include "api/index.h"
#include "config.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orgasm_control.h"
#include "system/websocket_handler.h"
#include "update_mode.h"
#include "util/restart_policy.h"
#include "util/wall_clock.h"
#include "version.h"
#include "wifi_manager.h"
#include <math.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char* TAG = "api:system";

// How long the restart task waits before it starts, so the reply leaves first.
#define RESTART_DELAY_MS 500
// The most a running recording may take to be stopped and saved before the restart goes ahead.
#define RESTART_RECORDING_WAIT_MS 3000
// The most closing the WebSocket sessions may take, and the time then given to the close frames
// and TCP FINs to leave.
#define RESTART_CLOSE_WAIT_MS 500
#define RESTART_LINGER_MS 100
// The most the last settings save may take (a configSet sent just before). In all, a restart
// happens at most about 6 s after the reply.
#define RESTART_CONFIG_WAIT_MS 2000

// The restart task's stack: esp_restart() runs the shutdown handlers (esp_wifi_stop) on it, as it
// did on the httpd task's 4096 before. The rest only waits; its margin is logged before the
// restart.
#define RESTART_TASK_STACK 4096

static volatile bool _restart_pending = false;

// Whether the restart may still go ahead: in the time it waits, another client, a plugin or the
// buttons may have started a session, or the Update menu an update (restart_policy_recheck).
static bool _restart_still_wanted(const char* when) {
    restart_recheck_t verdict = restart_policy_recheck(
        orgasm_control_get_output_mode() == OC_MANUAL_CONTROL,
        eom_hal_get_motor_speed(),
        update_mode_active()
    );
    if (verdict == RESTART_RECHECK_GO) return true;
    ESP_LOGW(
        TAG,
        "Restart dropped %s: %s",
        when,
        verdict == RESTART_RECHECK_UPDATE ? "a firmware update began" : "a session started"
    );
    return false;
}

// Called off: let go of what it holds and end; a new restart can be asked for.
static void _restart_drop(bool holds_work) {
    config_restart_dropped();
    if (holds_work) update_mode_end_work();
    _restart_pending = false;
    vTaskDelete(NULL);
}

/**
 * Restarts the device off the WebSocket task: the reply is sent after the command returns, and
 * the waiting for a recording and for the settings to be saved must not hold up the control loop
 * (which carries the stop out) nor other clients' commands. Checks again before each step that no
 * session or update has begun meanwhile, and drops the restart if one has.
 */
static void _restart_task(void* arg) {
    vTaskDelay(pdMS_TO_TICKS(RESTART_DELAY_MS));
    if (!_restart_still_wanted("after its delay")) {
        _restart_drop(false);
        return;
    }

    if (data_logger_file_open()) {
        // Stop the recording and let the writer save it, within a bound; then restart anyway.
        // An update that starts meanwhile takes over (it stops the recording itself).
        int64_t until_us = esp_timer_get_time() + RESTART_RECORDING_WAIT_MS * 1000LL;
        data_logger_reply_t reply;
        data_logger_result_t result = data_logger_request(false, RESTART_RECORDING_WAIT_MS, &reply);
        while (data_logger_file_open() && esp_timer_get_time() < until_us &&
               !update_mode_active()) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        ESP_LOGI(
            TAG,
            "Recording stopped for restart: result %d, %s",
            (int)result,
            data_logger_file_open() ? "still saving" : "closed"
        );
        if (!_restart_still_wanted("after stopping the recording")) {
            _restart_drop(false);
            return;
        }
    }

    // The clients see the connection end now, not after a TCP timeout. Before the settings are
    // saved: no configSet comes in after it.
    if (!websocket_close_all(RESTART_CLOSE_WAIT_MS)) {
        ESP_LOGW(TAG, "The WebSocket sessions were not all closed in time");
    }
    vTaskDelay(pdMS_TO_TICKS(RESTART_LINGER_MS));

    // A configSet sent just before is saved first; the settings file is then held, so no save
    // is cut short by the restart (a cut-short save leaves only config.json.bak).
    config_flush_for_restart(RESTART_CONFIG_WAIT_MS);

    // The update-mode work token only now, so the restart never holds up an update while it
    // waits: update_mode_enter() waits for work in progress.
    if (!update_mode_try_work()) {
        ESP_LOGW(TAG, "Restart dropped: a firmware update began");
        _restart_drop(false);
        return;
    }
    if (!_restart_still_wanted("right before it")) {
        _restart_drop(true);
        return;
    }

    ESP_LOGW(
        TAG,
        "Restarting (WebSocket restart); restart task stack: %u bytes never used",
        (unsigned)uxTaskGetStackHighWaterMark(NULL)
    );
    fflush(stdout);
    esp_restart();
}

/**
 * {"restart": {}}: replies {"restarting": true, "recording": <a recording is open and is stopped
 * first>}, then restarts. Refused with session_active while automatic or plugin mode runs or the
 * motor is on. A restart already accepted answers the same reply again and nothing more.
 */
static command_err_t
cmd_system_restart(cJSON* command, cJSON* response, websocket_client_t* client) {
    restart_policy_t verdict = restart_policy_check(
        _restart_pending,
        orgasm_control_get_output_mode() == OC_MANUAL_CONTROL,
        eom_hal_get_motor_speed()
    );

    if (verdict == RESTART_POLICY_SESSION_ACTIVE) {
        websocket_add_error(
            response,
            "Not while automatic or plugin mode is running or the motor is on: set manual mode "
            "and motor speed 0 first",
            "session_active"
        );
        return CMD_FAIL;
    }

    if (verdict == RESTART_POLICY_GO) {
        _restart_pending = true;
        if (xTaskCreate(&_restart_task, "ws_restart", RESTART_TASK_STACK, NULL, 2, NULL) != pdPASS) {
            _restart_pending = false;
            websocket_add_error(response, "Out of memory", "no_memory");
            return CMD_FAIL;
        }
        ESP_LOGI(TAG, "Restart requested by a WebSocket client");
    }

    cJSON_AddBoolToObject(response, "restarting", true);
    cJSON_AddBoolToObject(response, "recording", data_logger_file_open());
    return CMD_OK;
}

static const websocket_command_t cmd_system_restart_s = {
    .command = "restart",
    .func = &cmd_system_restart,
};

/**
 * {"time": {}}: read the clock. Replies {"time": <seconds since 1970, UTC>, "timeValid",
 * "synced" (set from a time server), "timeZone" (the time_zone setting), "local" (ISO 8601 with
 * the offset, "" if it cannot be formed)}. Changes nothing; setTime sets the clock.
 */
static command_err_t cmd_system_time(cJSON* command, cJSON* response, websocket_client_t* client) {
    time_t now = time(NULL);
    struct tm local;
    char iso[32] = "";
    if (localtime_r(&now, &local) != NULL) {
        wall_clock_iso_local(iso, sizeof(iso), (int64_t)now, &local);
    }

    cJSON_AddNumberToObject(response, "time", (double)now);
    cJSON_AddBoolToObject(response, "timeValid", wall_clock_epoch_valid((int64_t)now));
    cJSON_AddBoolToObject(response, "synced", wifi_manager_time_synced());
    cJSON_AddStringToObject(response, "timeZone", Config.time_zone);
    cJSON_AddStringToObject(response, "local", iso);
    return CMD_OK;
}

static const websocket_command_t cmd_system_time_s = {
    .command = "time",
    .func = &cmd_system_time,
};

/**
 * {"setTime": {"time": 1764900000, "timeZone": "PST8PDT,M3.2.0,M11.1.0"}} or {"setTime": 1764900000}:
 * set the clock (seconds since 1970, UTC) and/or the time_zone setting, for a device that cannot
 * reach a time server. The clock is set only until SNTP has set it: from then on SNTP is right and
 * a LAN client cannot move it (there is no authentication). Before that any client can set any
 * time from 2025 to 2038; a recording never overwrites another because of it (data_logger.c).
 * The time zone is a setting like configSet's time_zone: saved, and applied to local time at the
 * control loop's next pass (about 30 ms later; config_defs.c, _apply_pending_time_zone),
 * so a getTime sent right after may still show the old one.
 */
static command_err_t cmd_system_set_time(cJSON* command, cJSON* response, websocket_client_t* client) {
    const cJSON* time_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "time") : command;
    const cJSON* tz_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "timeZone") : NULL;
    int64_t epoch = 0;

    if (time_item == NULL && tz_item == NULL) {
        websocket_add_error(response, "Give time and/or timeZone", "invalid_argument");
        return CMD_FAIL;
    }
    if (time_item != NULL) {
        double value = cJSON_IsNumber(time_item) ? time_item->valuedouble : NAN;
        if (!isfinite(value) || value != floor(value) || value < (double)WALL_CLOCK_VALID_FROM ||
            value > (double)WALL_CLOCK_VALID_UNTIL) {
            websocket_add_error(
                response,
                "time must be whole seconds since 1970 (UTC), from 2025 to 2038-01-19",
                "invalid_argument"
            );
            return CMD_FAIL;
        }
        epoch = (int64_t)value;
    }
    if (tz_item != NULL && !(cJSON_IsString(tz_item) && wall_clock_tz_valid(tz_item->valuestring))) {
        websocket_add_error(response, "timeZone must be a POSIX TZ string", "invalid_argument");
        return CMD_FAIL;
    }

    // Nothing is changed until all of it is known to be good.
    if (tz_item != NULL && strcmp(tz_item->valuestring, Config.time_zone) != 0) {
        set_config_value("time_zone", tz_item->valuestring, NULL);
        config_enqueue_save(1);
    }

    bool synced = wifi_manager_time_synced();
    bool time_set = false;
    if (time_item != NULL && !synced) {
        struct timeval tv = { .tv_sec = (time_t)epoch, .tv_usec = 0 };
        time_set = settimeofday(&tv, NULL) == 0;
        if (time_set) ESP_LOGI(TAG, "Clock set by a client: %lld", (long long)epoch);
    }

    time_t now = time(NULL);
    cJSON_AddBoolToObject(response, "timeSet", time_set);
    cJSON_AddBoolToObject(response, "synced", synced);
    cJSON_AddNumberToObject(response, "time", (double)now);
    cJSON_AddBoolToObject(response, "timeValid", wall_clock_epoch_valid((int64_t)now));
    cJSON_AddStringToObject(response, "timeZone", Config.time_zone);
    return CMD_OK;
}

static const websocket_command_t cmd_system_set_time_s = {
    .command = "setTime",
    .func = &cmd_system_set_time,
};

static command_err_t cmd_system_info(cJSON* command, cJSON* response, websocket_client_t* client) {
    char buf[64] = { 0 };
    eom_hal_get_device_serial(buf, 64);

    cJSON_AddStringToObject(response, "device", "Edge-o-Matic 3000");
    cJSON_AddStringToObject(response, "serial", buf);
    cJSON_AddStringToObject(response, "hwVersion", eom_hal_get_version());
    cJSON_AddStringToObject(response, "fwVersion", EOM_VERSION);

    // Additive API capabilities, so a client can tell what this firmware supports. apiLevel goes up
    // by one with each set of additions; nothing is removed or renamed (the one exception:
    // configLoad, which never did anything, went in 2.1.1-dev.15).
    cJSON_AddNumberToObject(response, "apiLevel", 1);
    cJSON* features = cJSON_AddArrayToObject(response, "features");
    static const char* const feature_list[] = {
        "readingsHz",  "errorCodes",   "getWiFiStatus", "getSDStatus",
        "getState",    "streamEvents", "recordingState", "mark",
        "calibration", "configSchema", "readingsFull",   "denialReason",
        "pluginInstall", "logGet",       "serialCmd",      "readingsDropped",
        "recordingControl",
        "clientList", "pluginRemove", "setTime",      "configSave",
        "timeQuery",   "restartReply", "configRestart", "stop",
    };
    for (size_t i = 0; i < sizeof(feature_list) / sizeof(feature_list[0]); i++) {
        cJSON_AddItemToArray(features, cJSON_CreateString(feature_list[i]));
    }
    cJSON_AddNumberToObject(response, "readingsMaxHz", WS_READINGS_MAX_HZ);
    cJSON_AddNumberToObject(response, "maxFrame", WS_MAX_INBOUND_FRAME);
    cJSON_AddNumberToObject(response, "maxDepth", WS_MAX_JSON_DEPTH);
    return CMD_OK;
}

static const websocket_command_t cmd_system_info_s = {
    .command = "info",
    .func = &cmd_system_info,
};

/**
 * {"streamReadings": true}        subscribe to readings (and system status) at the default rate.
 * {"streamReadings": {"hz": 30}}  subscribe at a chosen rate (1..WS_READINGS_MAX_HZ); replies
 *                                 {"streamReadings": {"hz": <rate used>}}.
 * {"streamReadings": false}       stop readings broadcasts (system status stays subscribed).
 * Any other value subscribes at the default rate, as before. Firmware without rate support treats
 * the object form the same way, so clients can always send it.
 */
static command_err_t
cmd_system_stream_readings(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (client == NULL) return CMD_NOT_FOUND;

    if (cJSON_IsFalse(command)) {
        websocket_client_set_readings(client, false, 0);
        return CMD_OK;
    }

    double hz = WS_READINGS_DEFAULT_HZ;
    cJSON* hz_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "hz") : NULL;

    if (hz_item != NULL) {
        if (!cJSON_IsNumber(hz_item)) return CMD_ARG_ERR;
        hz = hz_item->valuedouble;
        if (!(hz >= 1)) hz = 1; // also catches NaN
        if (hz > WS_READINGS_MAX_HZ) hz = WS_READINGS_MAX_HZ;
        cJSON_AddNumberToObject(response, "hz", hz);
    }

    websocket_client_set_readings(client, true, (uint16_t)(1000.0 / hz + 0.5));
    client->broadcast_flags |= WS_BROADCAST_SYSTEM;
    return CMD_OK;
}

// {"getWiFiStatus": {}} -> {"getWiFiStatus": {"ssid", "ip", "rssi", "connected"}}
static command_err_t
cmd_system_get_wifi_status(cJSON* command, cJSON* response, websocket_client_t* client) {
    api_add_network_status(response);
    return CMD_OK;
}

// {"getSDStatus": {}} -> {"getSDStatus": {"size" (MB), "sizeBytes", "type"}}
static command_err_t
cmd_system_get_sd_status(cJSON* command, cJSON* response, websocket_client_t* client) {
    api_add_storage_status(response);
    return CMD_OK;
}

/**
 * {"streamEvents": true|false}: subscribe to or stop device event broadcasts, delivered as
 * {"event": {"name": "...", "value": n, "millis": n}}.
 */
static command_err_t
cmd_system_stream_events(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (client == NULL) return CMD_NOT_FOUND;

    if (cJSON_IsFalse(command)) {
        client->broadcast_flags &= ~WS_BROADCAST_EVENTS;
    } else {
        client->broadcast_flags |= WS_BROADCAST_EVENTS;
    }

    return CMD_OK;
}

static const websocket_command_t cmd_system_stream_readings_s = {
    .command = "streamReadings",
    .func = &cmd_system_stream_readings,
};

static const websocket_command_t cmd_system_stream_events_s = {
    .command = "streamEvents",
    .func = &cmd_system_stream_events,
};

static const websocket_command_t cmd_system_get_wifi_status_s = {
    .command = "getWiFiStatus",
    .func = &cmd_system_get_wifi_status,
};

static const websocket_command_t cmd_system_get_sd_status_s = {
    .command = "getSDStatus",
    .func = &cmd_system_get_sd_status,
};

void api_register_system(void) {
    websocket_register_command(&cmd_system_restart_s);
    websocket_register_command(&cmd_system_time_s);
    websocket_register_command(&cmd_system_set_time_s);
    websocket_register_command(&cmd_system_info_s);
    websocket_register_command(&cmd_system_stream_readings_s);
    websocket_register_command(&cmd_system_stream_events_s);
    websocket_register_command(&cmd_system_get_wifi_status_s);
    websocket_register_command(&cmd_system_get_sd_status_s);
}