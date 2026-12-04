#include "api/broadcast.h"
#include "api/index.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "system/websocket_handler.h"
#include "util/wall_clock.h"
#include "version.h"
#include "wifi_manager.h"
#include <math.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static const char* TAG = "api:system";

static command_err_t
cmd_system_restart(cJSON* command, cJSON* response, websocket_client_t* client) {
    fflush(stdout);
    esp_restart();
    return CMD_NOT_FOUND;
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
 * The time zone is a setting like configSet's time_zone, saved and applied at once.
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
    // by one with each set of additions; nothing is ever removed or renamed.
    cJSON_AddNumberToObject(response, "apiLevel", 1);
    cJSON* features = cJSON_AddArrayToObject(response, "features");
    static const char* const feature_list[] = {
        "readingsHz",  "errorCodes",   "getWiFiStatus", "getSDStatus",
        "getState",    "streamEvents", "recordingState", "mark",
        "calibration", "configSchema", "readingsFull",   "denialReason",
        "pluginInstall", "logGet",       "serialCmd",      "readingsDropped",
        "recordingControl",
        "clientList", "pluginRemove", "setTime",      "configSave",
        "timeQuery",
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