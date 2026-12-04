/**
 * Recordings over the WebSocket (2.1.1): "logList" lists the CSV recordings on the SD card and
 * "logGet" reads one, a piece at a time. Each command opens, reads and closes: nothing is kept
 * between them.
 */
#include "api/index.h"
#include "data_logger.h"
#include "eom-hal.h"
#include "orgasm_control.h"
#include "system/websocket_handler.h"
#include "update_mode.h"
#include "util/base64.h"
#include "util/json_print.h"
#include "util/transfer.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOG_LIST_PAGE_BYTES 3072
// {"name":"","size":4294967295,"recording":true} and a comma
#define LOG_LIST_ENTRY_MAX (TRANSFER_LOG_NAME_MAX + 48)
#define LOG_PATH_MAX (TRANSFER_LOG_NAME_MAX + 32)

static command_err_t _fail(cJSON* response, const char* message, const char* code) {
    websocket_add_error(response, message, code);
    return CMD_FAIL;
}

/** A whole number from 0 to `max` in a JSON number. */
static bool _whole(const cJSON* item, double max, uint32_t* out) {
    if (!cJSON_IsNumber(item)) return false;
    double value = item->valuedouble;
    if (!(value >= 0 && value <= max) || value != (double)(uint32_t)value) return false;
    *out = (uint32_t)value;
    return true;
}

static bool _log_path(char* path, const char* name) {
    int n = snprintf(path, LOG_PATH_MAX, "%s/%s", eom_hal_get_sd_mount_point(), name);
    return n > 0 && n < LOG_PATH_MAX;
}

/**
 * {"logList": {"offset": 0}}: the recordings in the card's top folder, a page at a time, in the
 * order the card lists them.
 */
static command_err_t cmd_log_list(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* offset_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "offset") : NULL;
    uint32_t offset = 0;
    if (offset_item != NULL && !_whole(offset_item, 4294967295.0, &offset)) return CMD_ARG_ERR;

    if (update_mode_active()) return _fail(response, "Not during a firmware update", "updating");
    if (eom_hal_get_sd_size_bytes() <= 0) return _fail(response, "No SD card", "no_sd");

    char recording[TRANSFER_LOG_NAME_MAX + 1];
    data_logger_get_recording_name(recording, sizeof(recording));

    DIR* dir = opendir(eom_hal_get_sd_mount_point());
    if (dir == NULL) return _fail(response, "Cannot read the SD card", "read_failed");

    char* logs = malloc(LOG_LIST_PAGE_BYTES);
    if (logs == NULL) {
        closedir(dir);
        return _fail(response, "Out of memory", "no_memory");
    }

    size_t used = 0, count = 0;
    uint32_t index = 0;
    bool more = false;
    struct dirent* entry;
    logs[used++] = '[';

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_type != DT_REG || !transfer_valid_log_name(entry->d_name)) continue;
        if (index++ < offset) continue;

        // Room for this entry at its longest and the closing bracket, or it starts the next page.
        if (used + LOG_LIST_ENTRY_MAX + 2 > LOG_LIST_PAGE_BYTES) {
            more = true;
            index--;
            break;
        }

        char path[LOG_PATH_MAX];
        struct stat st;
        bool known = _log_path(path, entry->d_name) && stat(path, &st) == 0;
        bool open = !strcmp(entry->d_name, recording);
        int len = snprintf(
            logs + used, LOG_LIST_ENTRY_MAX, "%s{\"name\":\"%s\",\"size\":%lu%s}",
            count > 0 ? "," : "", entry->d_name, known ? (unsigned long)(uint32_t)st.st_size : 0UL,
            open ? ",\"recording\":true" : ""
        );
        if (len <= 0 || len >= LOG_LIST_ENTRY_MAX) {
            logs[used] = '\0'; // cannot happen with a valid name; leave the entry out
            continue;
        }
        used += (size_t)len;
        count++;
    }
    closedir(dir);

    logs[used++] = ']';
    logs[used] = '\0';

    // A reply that lost "next" to a failed allocation must not pass for the whole list.
    bool added = cJSON_AddNumberToObject(response, "offset", offset) != NULL &&
                 cJSON_AddNumberToObject(response, "count", count) != NULL &&
                 (!more || cJSON_AddNumberToObject(response, "next", index) != NULL);

    if (!added) {
        free(logs);
    } else if (json_add_owned(response, "logs", logs, true)) {
        return CMD_OK;
    }
    return _fail(response, "Out of memory", "no_memory");
}

static const websocket_command_t cmd_log_list_s = {
    .command = "logList",
    .func = &cmd_log_list,
};

/**
 * Reading a recording keeps the card busy, so it waits until nothing else needs it: no session,
 * and no recording being written (reading the file that is being written would also see it half
 * saved).
 * @return true if an error was added to the response.
 */
static bool _get_refused(cJSON* response) {
    if (update_mode_active()) {
        websocket_add_error(response, "Not during a firmware update", "updating");
        return true;
    }
    if (orgasm_control_get_output_mode() != OC_MANUAL_CONTROL || eom_hal_get_motor_speed() > 0) {
        websocket_add_error(
            response,
            "Not while automatic or plugin mode is running or the motor is on: set manual mode "
            "and motor speed 0 first",
            "session_active"
        );
        return true;
    }
    // Also while a stopped recording is still being saved.
    if (data_logger_file_open()) {
        websocket_add_error(response, "Not while a recording is running", "recording_active");
        return true;
    }
    if (eom_hal_get_sd_size_bytes() <= 0) {
        websocket_add_error(response, "No SD card", "no_sd");
        return true;
    }
    return false;
}

/**
 * {"logGet": {"name": "log-20261204-101500.csv", "offset": 0, "length": 2048}}: up to `length`
 * bytes of a recording from `offset`, in base64.
 */
static command_err_t cmd_log_get(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* name_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "name") : NULL;
    cJSON* offset_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "offset") : NULL;
    cJSON* length_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "length") : NULL;
    const char* name = cJSON_IsString(name_item) ? name_item->valuestring : NULL;
    uint32_t offset = 0, length = TRANSFER_CHUNK_MAX;
    char path[LOG_PATH_MAX];

    if (!transfer_valid_log_name(name) || !_log_path(path, name)) {
        return _fail(
            response, "name must be a recording's file name, as logList gives it", "invalid_argument"
        );
    }
    if ((offset_item != NULL && !_whole(offset_item, 4294967295.0, &offset)) ||
        (length_item != NULL &&
         (!_whole(length_item, TRANSFER_CHUNK_MAX, &length) || length == 0))) {
        cJSON_AddNumberToObject(response, "chunk", TRANSFER_CHUNK_MAX);
        return CMD_ARG_ERR;
    }

    if (_get_refused(response)) return CMD_FAIL;

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        websocket_add_error(response, "No such recording", "not_found");
        return CMD_NOT_FOUND;
    }
    uint32_t size = (uint32_t)st.st_size;
    if (offset > size) {
        cJSON_AddNumberToObject(response, "size", size);
        return _fail(response, "offset is past the end of the file", "bad_offset");
    }
    if (length > size - offset) length = size - offset;

    size_t text_room = BASE64_ENCODED_LEN(length) + 1;
    uint8_t* bytes = malloc(length > 0 ? length : 1);
    char* text = malloc(text_room);
    FILE* f = bytes != NULL && text != NULL ? fopen(path, "rb") : NULL;
    bool read_ok = f != NULL && fseek(f, (long)offset, SEEK_SET) == 0 &&
                   fread(bytes, 1, length, f) == length;
    if (f != NULL) fclose(f);

    if (!read_ok) {
        bool no_memory = bytes == NULL || text == NULL;
        free(bytes);
        free(text);
        return no_memory ? _fail(response, "Out of memory", "no_memory")
                         : _fail(response, "Cannot read the recording", "read_failed");
    }

    uint32_t crc = transfer_crc32(0, bytes, length);
    base64_encode(bytes, length, text);
    free(bytes);

    // A reply that lost a field to a failed allocation must not pass for a whole one.
    bool added = cJSON_AddStringToObject(response, "name", name) != NULL &&
                 cJSON_AddNumberToObject(response, "size", size) != NULL &&
                 cJSON_AddNumberToObject(response, "offset", offset) != NULL &&
                 cJSON_AddNumberToObject(response, "length", length) != NULL &&
                 cJSON_AddNumberToObject(response, "crc32", crc) != NULL &&
                 cJSON_AddNumberToObject(response, "next", offset + length) != NULL &&
                 cJSON_AddBoolToObject(response, "eof", offset + length >= size) != NULL;

    if (!added) {
        free(text);
    } else if (json_add_owned(response, "data", text, false)) {
        return CMD_OK;
    }
    return _fail(response, "Out of memory", "no_memory");
}

static const websocket_command_t cmd_log_get_s = {
    .command = "logGet",
    .func = &cmd_log_get,
};

void api_register_fsutils(void) {
    websocket_register_command(&cmd_log_list_s);
    websocket_register_command(&cmd_log_get_s);
}
