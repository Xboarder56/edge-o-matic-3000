#include "config.h"
#include "SDHelper.h"
#include "api/index.h"
#include "config_defs.h"
#include "eom-hal.h"
#include "esp_err.h"
#include "system/config_saver.h"
#include "system/websocket_handler.h"
#include "ui/ui.h"
#include "util/config_schema.h"
#include "util/json_print.h"
#include "util/wall_clock.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static command_err_t cmd_config_list(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON_AddStringToObject(response, "_filename", Config._filename);
    config_to_json(response, &Config);
    return CMD_OK;
}

static const websocket_command_t cmd_config_list_s = {
    .command = "configList",
    .func = &cmd_config_list,
};

// How long configSave waits for the save. Within the WebSocket task's receive timeout (5 s); a
// card that takes longer is answered save_failed while the save goes on.
#define CONFIG_SAVE_WAIT_MS 4000

/**
 * {"configSave": {}}: write the settings to their file on the card now (Config._filename, the
 * file they were loaded from). configSet already saves by itself, a moment later; this is for a
 * client that wants to know the file is written. Takes no path: the settings go only to the file
 * the device reads them from. Written by the settings saver's task (system/config_saver.h), as
 * every save is, and waited for here: the control loop never waits for the card, and this task's
 * stack never holds the card's write path. No event is sent unless a change was waiting to be
 * saved: the settings did not change.
 *
 * Reply {"saved": true, "path": "/config.json"}; refused with no_sd or save_failed.
 */
static command_err_t cmd_config_save(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (eom_hal_get_sd_size_bytes() <= 0) {
        websocket_add_error(response, "No SD card", "no_sd");
        return CMD_FAIL;
    }
    if (Config._filename[0] == '\0') {
        websocket_add_error(response, "No settings file name", "save_failed");
        return CMD_FAIL;
    }

    esp_err_t err = config_saver_save_and_wait(CONFIG_SAVE_WAIT_MS);
    if (err == ESP_ERR_INVALID_STATE) {
        // config_save_to_sd()'s answer when there is no card.
        websocket_add_error(response, "No SD card", "no_sd");
        return CMD_FAIL;
    }
    if (err != ESP_OK) {
        char message[80];
        snprintf(
            message, sizeof(message), "%s (%s)",
            err == ESP_ERR_TIMEOUT ? "The card did not finish in time; the save goes on"
                                   : "Could not write the settings file",
            esp_err_to_name(err)
        );
        websocket_add_error(response, message, "save_failed");
        return CMD_FAIL;
    }

    // The path on the card, as pluginList and logList give it (without the mount point).
    const char* path = Config._filename;
    size_t mount_len = strlen(eom_hal_get_sd_mount_point());
    if (strncmp(path, eom_hal_get_sd_mount_point(), mount_len) == 0) path += mount_len;
    cJSON_AddBoolToObject(response, "saved", true);
    cJSON_AddStringToObject(response, "path", path);
    return CMD_OK;
}

static const websocket_command_t cmd_config_save_s = {
    .command = "configSave",
    .func = &cmd_config_save,
};

/**
 * The first member of a configSet that would change a setting only someone at the device may
 * change (config_schema_is_local_only), or NULL. Every member is looked at, so a second member
 * of the same name or one in other letter case does not get past. A member that repeats the
 * value the setting already has is not a change: a client that sends back everything configList
 * gave it keeps working.
 */
static const cJSON* _local_only_change(const cJSON* command) {
    for (const cJSON* member = command->child; member != NULL; member = member->next) {
        if (member->string == NULL || !config_schema_is_local_only(member->string)) continue;

        // The settings of this kind are booleans, which read as "true" or "false". Only a JSON
        // true or false can repeat one: a number or a string is refused even where the settings
        // code would take it. (A setting of another type would need its comparison added here.)
        char current[8] = "";
        if (!cJSON_IsBool(member) || !get_config_value(member->string, current, sizeof(current)) ||
            strcmp(current, cJSON_IsTrue(member) ? "true" : "false") != 0) {
            return member;
        }
    }
    return NULL;
}

static command_err_t cmd_config_set(cJSON* command, cJSON* response, websocket_client_t* client) {
    if (!cJSON_IsObject(command)) return CMD_ARG_ERR;

    // Nothing of the command is applied if any part of it is refused.
    const cJSON* local = _local_only_change(command);
    if (local != NULL) {
        char message[112];
        snprintf(
            message,
            sizeof(message),
            "%s can be changed only on the device: its menu or config.json on the SD card",
            local->string
        );
        websocket_add_error(response, message, "local_only");
        return CMD_FAIL;
    }
    // From a file the device would fall back to UTC0; a client is told instead.
    const cJSON* tz = cJSON_GetObjectItem(command, "time_zone");
    if (tz != NULL && !(cJSON_IsString(tz) && wall_clock_tz_valid(tz->valuestring))) {
        websocket_add_error(response, "time_zone must be a POSIX TZ string", "invalid_argument");
        return CMD_FAIL;
    }

    // Settings read only at start-up (CFG_RESTART in config.c) are listed when their value
    // changed; the members are left out otherwise. If the list cannot be built for lack of
    // memory, restartNeeded is still given.
    cJSON* restart_keys = cJSON_CreateArray();
    size_t restart = json_to_config_merge(command, &Config, restart_keys);
    config_enqueue_save(1);
    ui_redraw_all();

    if (restart > 0) {
        cJSON_AddBoolToObject(response, "restartNeeded", true);
        if (restart_keys != NULL && cJSON_AddItemToObject(response, "restartKeys", restart_keys)) {
            restart_keys = NULL; // the response owns it now
        }
    }
    cJSON_Delete(restart_keys);

    // json_to_config_merge() validates the values and applies sensor_sensitivity to the hardware.
    return CMD_OK;
}

static const websocket_command_t cmd_config_set_s = {
    .command = "configSet",
    .func = &cmd_config_set,
};

// Most JSON text of setting descriptions in one configSchema reply. The whole schema is about
// 10 KB with help texts, more than is worth holding in memory at once on this device, so it is
// sent in pages: one page costs this much heap twice over for a moment (the page, then the reply
// frame that contains it).
#define CONFIG_SCHEMA_PAGE_BYTES 3072

/**
 * {"configSchema": {}}                 first page of the description of every setting
 * {"configSchema": {"offset": N}}      the page starting at setting number N
 * {"configSchema": {"key": "od_mode"}} one setting
 * {"configSchema": {"help": false}}    leave the help texts out (the whole schema in two pages)
 *
 * Replies {"total", "offset", "count", "items": [...]} and, while settings remain, "next": the
 * offset to ask for. The descriptions come from the config definitions themselves; see
 * util/config_schema.h. Current values are not included (configList has them).
 */
static command_err_t
cmd_config_schema(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* offset_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "offset") : NULL;
    cJSON* key_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "key") : NULL;
    cJSON* help_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "help") : NULL;

    size_t total = config_schema_count();
    size_t offset = 0;

    if (offset_item != NULL) {
        double value = offset_item->valuedouble;
        if (!cJSON_IsNumber(offset_item) || !(value >= 0 && value <= (double)total) ||
            value != (double)(size_t)value) {
            return CMD_ARG_ERR;
        }
        offset = (size_t)value;
    }
    if (key_item != NULL && (!cJSON_IsString(key_item) || key_item->valuestring == NULL)) {
        return CMD_ARG_ERR;
    }
    if (help_item != NULL && !cJSON_IsBool(help_item)) return CMD_ARG_ERR;
    bool with_help = help_item == NULL || cJSON_IsTrue(help_item);

    char* items = malloc(CONFIG_SCHEMA_PAGE_BYTES);
    if (items == NULL) {
        websocket_add_error(response, "Out of memory", "no_memory");
        return CMD_FAIL;
    }

    size_t used = 0, count = 0, index = offset;
    items[used++] = '[';

    for (; index < total; index++) {
        config_schema_item_t item;
        if (!config_schema_get(index, &Config, &item)) {
            free(items);
            websocket_add_error(response, "Out of memory", "no_memory");
            return CMD_FAIL;
        }
        if (key_item != NULL && strcasecmp(key_item->valuestring, item.key) != 0) continue;

        // Room for a separating comma before the item and the closing bracket after it.
        size_t room = CONFIG_SCHEMA_PAGE_BYTES - used - 2;
        int len = config_schema_write_item(items + used + (count > 0), room, &item, with_help);
        if (len < 0) {
            if (count > 0) break; // the page is full: this setting starts the next one
            free(items);
            websocket_add_error(response, "Setting description too large", "failed");
            return CMD_FAIL;
        }
        if (count > 0) items[used++] = ',';
        used += (size_t)len;
        count++;

        if (key_item != NULL) {
            offset = index;
            index = total - 1; // one setting was asked for and found: no "next"
        }
    }

    items[used++] = ']';
    items[used] = '\0';

    if (key_item != NULL && count == 0) {
        free(items);
        websocket_add_error(response, "No such setting", "not_found");
        return CMD_NOT_FOUND;
    }

    // A reply that lost a field to a failed allocation must not pass for a whole one: without
    // "next" a client would take the schema for complete.
    bool added = cJSON_AddNumberToObject(response, "total", total) != NULL &&
                 cJSON_AddNumberToObject(response, "offset", offset) != NULL &&
                 cJSON_AddNumberToObject(response, "count", count) != NULL &&
                 (index >= total || cJSON_AddNumberToObject(response, "next", index) != NULL);

    // The page is already JSON: hand the buffer to the reply as it is (cJSON frees it).
    if (!added) {
        free(items);
    } else if (json_add_owned(response, "items", items, true)) {
        return CMD_OK;
    }

    websocket_add_error(response, "Out of memory", "no_memory");
    return CMD_FAIL;
}

static const websocket_command_t cmd_config_schema_s = {
    .command = "configSchema",
    .func = &cmd_config_schema,
};

void api_register_config(void) {
    websocket_register_command(&cmd_config_schema_s);
    websocket_register_command(&cmd_config_list_s);
    websocket_register_command(&cmd_config_save_s);
    websocket_register_command(&cmd_config_set_s);
}