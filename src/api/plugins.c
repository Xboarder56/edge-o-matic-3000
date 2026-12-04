/**
 * Plugin management over the WebSocket (2.1.1): "pluginInstall" puts a plugin's JSON on the SD
 * card, in chunks. The plugin is loaded at the next restart, like one copied to the card by hand.
 * "pluginRemove" renames a plugin's file to .off, so that it is not loaded at the next restart.
 *
 * All commands run on the HTTP server task, one at a time, so the upload state needs no lock.
 */
#include "api/broadcast.h"
#include "api/index.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "orgasm_control.h"
#include "system/action_manager.h"
#include "system/websocket_handler.h"
#include "ui/toast.h"
#include "update_mode.h"
#include "util/base64.h"
#include "util/i18n.h"
#include "util/plugin_files.h"
#include "util/transfer.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const char* TAG = "api/plugins";

#define PLUGIN_DIR "plugins"
#define PLUGIN_FILE "plugin.json"
#define JSON_EXT ".json"
#define EXT_LEN 5
// Next to the plugin file. Neither name ends in ".json", so the loader passes them over.
#define TEMP_EXT ".part"
#define BACKUP_EXT ".prev"

#define INSTALL_PATH_MAX 128
#define VERIFY_BUFFER_BYTES 1024

static struct {
    bool active;
    bool replaces; // the target existed when the upload began
    char name[TRANSFER_PLUGIN_NAME_MAX + 1];
    char target[INSTALL_PATH_MAX]; // where the plugin file goes, ending in ".json"
    char temp[INSTALL_PATH_MAX];   // where it is put together
    transfer_upload_t upload;
} install;

static command_err_t _fail(cJSON* response, const char* message, const char* code) {
    websocket_add_error(response, message, code);
    return CMD_FAIL;
}

/** `path` with its ".json" replaced by `ext` (which is as long). */
static void _sibling(char* out, const char* path, const char* ext) {
    size_t len = strlen(path);
    memcpy(out, path, len - EXT_LEN);
    strcpy(out + len - EXT_LEN, ext);
}

static void _abandon(void) {
    if (install.active) unlink(install.temp);
    install.active = false;
}

static bool _exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

/**
 * Nothing is written to the card during a session, and nothing while a firmware update runs.
 * @return true if an error was added to the response.
 */
static bool _refused(cJSON* response) {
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
    if (eom_hal_get_sd_size_bytes() <= 0) {
        websocket_add_error(response, "No SD card", "no_sd");
        return true;
    }
    return false;
}

/** A whole number from 0 to `max` in a JSON number. */
static bool _whole(const cJSON* item, double max, uint32_t* out) {
    if (!cJSON_IsNumber(item)) return false;
    double value = item->valuedouble;
    if (!(value >= 0 && value <= max) || value != (double)(uint32_t)value) return false;
    *out = (uint32_t)value;
    return true;
}

/**
 * Where plugin `name` lives: the file it was loaded from if it is loaded, so that the new file
 * takes the old one's place wherever that is, otherwise /plugins/<name>/plugin.json.
 */
static bool _find_target(const char* name, char* target, bool* make_folder) {
    const char* loaded = action_manager_get_plugin_path(name);
    size_t len = loaded != NULL ? strlen(loaded) : 0;
    *make_folder = false;

    if (loaded != NULL) {
        if (len <= EXT_LEN || len >= INSTALL_PATH_MAX || strcmp(loaded + len - EXT_LEN, JSON_EXT)) {
            return false;
        }
        strcpy(target, loaded);
        return true;
    }

    *make_folder = true;
    int n = snprintf(
        target, INSTALL_PATH_MAX, "%s/%s/%s/%s", eom_hal_get_sd_mount_point(), PLUGIN_DIR, name,
        PLUGIN_FILE
    );
    return n > 0 && n < INSTALL_PATH_MAX;
}

static bool _make_dir(const char* path) {
    return mkdir(path, 0775) == 0 || errno == EEXIST || _exists(path);
}

/** {"pluginInstall": {"name": "foo", "size": 1234, "crc32": 305419896}} */
static command_err_t _begin(cJSON* command, cJSON* response, const char* name) {
    uint32_t size = 0, crc = 0;
    cJSON* crc_item = cJSON_GetObjectItem(command, "crc32");

    if (!_whole(cJSON_GetObjectItem(command, "size"), 4294967295.0, &size) || size == 0 ||
        (crc_item != NULL && !_whole(crc_item, 4294967295.0, &crc))) {
        return CMD_ARG_ERR;
    }
    if (size > TRANSFER_PLUGIN_MAX_BYTES) {
        cJSON_AddNumberToObject(response, "maxSize", TRANSFER_PLUGIN_MAX_BYTES);
        return _fail(response, "Plugin file too large", "too_large");
    }

    // An upload left unfinished, by this client or another, ends here.
    _abandon();

    bool make_folder = false;
    if (!_find_target(name, install.target, &make_folder)) {
        return _fail(response, "The loaded plugin's file cannot be replaced from here", "failed");
    }
    _sibling(install.temp, install.target, TEMP_EXT);

    if (make_folder) {
        char folder[INSTALL_PATH_MAX];
        snprintf(folder, sizeof(folder), "%s/%s", eom_hal_get_sd_mount_point(), PLUGIN_DIR);
        bool made = _make_dir(folder);
        // The target is <folder>/<name>/plugin.json: cut it back to <folder>/<name>.
        strcpy(folder, install.target);
        *strrchr(folder, '/') = '\0';
        if (!made || !_make_dir(folder)) {
            return _fail(response, "Cannot create the plugin folder on the SD card", "write_failed");
        }
    }

    unlink(install.temp);
    FILE* f = fopen(install.temp, "wb");
    if (f == NULL || fclose(f) != 0) {
        return _fail(response, "Cannot write to the SD card", "write_failed");
    }

    transfer_upload_begin(&install.upload, size, TRANSFER_PLUGIN_MAX_BYTES, crc_item != NULL, crc);
    strcpy(install.name, name);
    install.replaces = _exists(install.target);
    install.active = true;

    if (cJSON_AddNumberToObject(response, "size", size) == NULL ||
        cJSON_AddNumberToObject(response, "chunk", TRANSFER_CHUNK_MAX) == NULL ||
        cJSON_AddNumberToObject(response, "next", 0) == NULL ||
        cJSON_AddBoolToObject(response, "replaces", install.replaces) == NULL) {
        _abandon();
        return _fail(response, "Out of memory", "no_memory");
    }
    return CMD_OK;
}

static long _file_size(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/** The file on the card is what was sent: same length, same checksum. */
static bool _verify_file(void) {
    uint8_t* buffer = malloc(VERIFY_BUFFER_BYTES);
    FILE* f = fopen(install.temp, "rb");
    uint32_t crc = 0, total = 0;
    size_t n;

    if (buffer != NULL && f != NULL) {
        while ((n = fread(buffer, 1, VERIFY_BUFFER_BYTES, f)) > 0) {
            crc = transfer_crc32(crc, buffer, n);
            total += (uint32_t)n;
            if (total > install.upload.size) break;
        }
    }
    bool ok = buffer != NULL && f != NULL && !ferror(f) && total == install.upload.size &&
              crc == install.upload.crc;
    if (f != NULL) fclose(f);
    free(buffer);
    return ok;
}

/**
 * Put the finished file in place. FAT cannot rename onto an existing file, so the old one steps
 * aside first and comes back if the new one cannot take its place. A power cut between the two
 * renames leaves the old file as plugin.prev and no plugin.json: the next start puts it back
 * (action_manager_load_all_plugins). A plugin loaded from a flat /plugins/<name>.json file is not
 * restored that way. A plugin.off from an earlier pluginRemove goes first: next to it, the boot
 * would take plugin.prev for a removed plugin's and leave it.
 */
static bool _put_in_place(void) {
    char backup[INSTALL_PATH_MAX], off[INSTALL_PATH_MAX];
    _sibling(backup, install.target, BACKUP_EXT);
    bool existed = _exists(install.target);

    if (existed && plugin_file_swap_ext(off, sizeof(off), install.target, JSON_EXT, PLUGIN_FILE_OFF)) {
        unlink(off);
        if (_exists(off)) return false;
    }
    unlink(backup);
    if (existed && rename(install.target, backup) != 0) return false;
    if (rename(install.temp, install.target) != 0) {
        if (existed) rename(backup, install.target);
        return false;
    }
    if (existed) unlink(backup);
    return true;
}

static command_err_t _finish(cJSON* response) {
    transfer_err_t err = transfer_upload_finish(&install.upload, install.name);

    if (err != TRANSFER_OK) {
        _abandon();
        if (err == TRANSFER_ERR_CRC) return _fail(response, "Checksum mismatch", "crc_mismatch");
        if (err == TRANSFER_ERR_NAME) {
            cJSON_AddStringToObject(response, "pluginName", install.upload.name);
            return _fail(
                response, "The plugin's \"name\" is not the name it is installed under",
                "name_mismatch"
            );
        }
        return _fail(response, "Not a complete JSON object", "invalid_json");
    }

    // The reply is written before the file is put in place: once it is there, nothing that can
    // fail for lack of memory stands between it and a reply that says so.
    static const char* const said[] = { "version", "path", "replaced", "restartNeeded", "installed" };
    const char* shown = install.target + strlen(eom_hal_get_sd_mount_point());
    bool ready = cJSON_AddStringToObject(response, said[0], install.upload.version) != NULL &&
                 cJSON_AddStringToObject(response, said[1], shown) != NULL &&
                 cJSON_AddBoolToObject(response, said[2], install.replaces) != NULL &&
                 cJSON_AddBoolToObject(response, said[3], true) != NULL &&
                 cJSON_AddBoolToObject(response, said[4], true) != NULL;
    bool placed = ready && _verify_file() && _put_in_place();

    if (!placed) {
        for (size_t i = 0; i < sizeof(said) / sizeof(said[0]); i++) {
            cJSON_DeleteItemFromObject(response, said[i]);
        }
        _abandon();
        return ready ? _fail(response, "Writing to the SD card failed", "write_failed")
                     : _fail(response, "Out of memory", "no_memory");
    }
    install.active = false;

    ESP_LOGI(
        TAG, "Plugin %s %s installed (%u bytes) as %s", install.name, install.upload.version,
        (unsigned)install.upload.size, shown
    );

    ui_toast("%s\n%s\n%s", _("Plugin installed:"), install.name, _("Restart to load it."));
    api_broadcast_plugin_installed(install.name, install.upload.version, install.upload.size);
    return CMD_OK;
}

/** {"pluginInstall": {"name": "foo", "offset": 0, "data": "<base64>"}} */
static command_err_t _chunk(cJSON* command, cJSON* response, const char* name) {
    cJSON* data = cJSON_GetObjectItem(command, "data");
    uint32_t offset = 0;

    if (!cJSON_IsString(data) || data->valuestring == NULL ||
        !_whole(cJSON_GetObjectItem(command, "offset"), 4294967295.0, &offset)) {
        return CMD_ARG_ERR;
    }
    if (!install.active || strcmp(install.name, name) != 0) {
        return _fail(response, "No upload of this plugin is in progress: begin again", "no_upload");
    }

    // Decoded in place: the text is not needed again and the bytes are fewer.
    size_t text_len = strlen(data->valuestring);
    int len = text_len > BASE64_ENCODED_LEN(TRANSFER_CHUNK_MAX)
                  ? -1
                  : base64_decode(
                        data->valuestring, text_len, (uint8_t*)data->valuestring, text_len
                    );
    if (len <= 0) {
        cJSON_AddNumberToObject(response, "chunk", TRANSFER_CHUNK_MAX);
        return _fail(response, "data is not base64, is empty or is too long", "invalid_argument");
    }
    // The text limit lets through a little more than TRANSFER_CHUNK_MAX bytes (2732 characters
    // decode to as many as 2049).
    if (len > TRANSFER_CHUNK_MAX) {
        cJSON_AddNumberToObject(response, "chunk", TRANSFER_CHUNK_MAX);
        return _fail(response, "Chunk too large", "invalid_argument");
    }

    transfer_err_t err =
        transfer_upload_chunk(&install.upload, offset, (const uint8_t*)data->valuestring, len);
    // Without "next" the sender cannot go on, so an upload that cannot say it ends here.
    if (cJSON_AddNumberToObject(response, "next", install.upload.received) == NULL) {
        _abandon();
        return _fail(response, "Out of memory", "no_memory");
    }

    if (err == TRANSFER_ERR_OFFSET) {
        return _fail(response, "Not the offset expected next", "bad_offset");
    }
    if (err == TRANSFER_ERR_OVERFLOW) {
        return _fail(response, "More data than the size announced", "invalid_argument");
    }
    if (err != TRANSFER_OK) {
        _abandon();
        return _fail(
            response, "Not a JSON object, or nested too deep for the plugin loader", "invalid_json"
        );
    }

    // The part file must hold exactly what was accepted before this chunk.
    FILE* f = _file_size(install.temp) == (long)offset ? fopen(install.temp, "ab") : NULL;
    bool written = f != NULL && fwrite(data->valuestring, 1, len, f) == (size_t)len;
    if (f != NULL && fclose(f) != 0) written = false;
    if (!written) {
        _abandon();
        return _fail(response, "Writing to the SD card failed", "write_failed");
    }

    if (install.upload.received < install.upload.size) return CMD_OK;
    return _finish(response);
}

static command_err_t
cmd_plugin_install(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* name_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "name") : NULL;
    const char* name = cJSON_IsString(name_item) ? name_item->valuestring : NULL;

    if (!transfer_valid_plugin_name(name)) {
        return _fail(
            response, "name must be 1 to 32 letters, digits, '-' or '_', as in the plugin's \"name\"",
            "invalid_argument"
        );
    }
    if (cJSON_AddStringToObject(response, "name", name) == NULL) {
        return _fail(response, "Out of memory", "no_memory");
    }

    if (cJSON_IsTrue(cJSON_GetObjectItem(command, "abort"))) {
        bool mine = install.active && !strcasecmp(install.name, name);
        if (mine) _abandon();
        cJSON_AddBoolToObject(response, "aborted", mine);
        return CMD_OK;
    }

    if (_refused(response)) return CMD_FAIL;

    return cJSON_HasObjectItem(command, "data") ? _chunk(command, response, name)
                                                : _begin(command, response, name);
}

static const websocket_command_t cmd_plugin_install_s = {
    .command = "pluginInstall",
    .func = &cmd_plugin_install,
};

// pluginRemove's path buffers: on the heap, not on the WebSocket task's stack, under which the
// card's rename path and the log lines (a full vfprintf each) still have to fit.
typedef struct {
    char probe[PLUGIN_FILE_PATH_MAX];
    char files[PLUGIN_FILE_CANDIDATES_MAX][PLUGIN_FILE_PATH_MAX];
    char off[PLUGIN_FILE_PATH_MAX];
    char prev[PLUGIN_FILE_PATH_MAX];
} remove_paths_t;

/**
 * {"pluginRemove": {"name": "foo"}}: turn plugin foo off from the next restart, by renaming its
 * file plugin.json (or <file>.json) to plugin.off. Nothing is deleted but a plugin.prev left by an
 * install, and the plugin's settings in /plugincfg stay. A running plugin is not unloaded: freeing
 * it while its driver instances live is not safe, so it runs until the restart.
 *
 * Every file the plugin may load from is turned off: the one it was loaded from, and
 * /plugins/<name>/plugin.json and /plugins/<name>.json, of which the loader only takes the first
 * it finds. The reply is built before anything is renamed, so that running short of memory
 * changes nothing; a rename that fails stops there, and sending the command again finishes it.
 */
static command_err_t _plugin_remove(cJSON* response, const char* name, remove_paths_t* p) {
    const char* mount = eom_hal_get_sd_mount_point();
    const char* loaded = action_manager_get_plugin_path(name);
    // A loaded file whose path is too long for the buffers here would be left on and the reply
    // would still say removed: refuse instead.
    if (loaded != NULL &&
        !plugin_file_swap_ext(p->probe, sizeof(p->probe), loaded, JSON_EXT, PLUGIN_FILE_PREV)) {
        return _fail(
            response, "The plugin's file path is too long to change here; rename it on the card",
            "path_too_long"
        );
    }
    char (*files)[PLUGIN_FILE_PATH_MAX] = p->files;
    size_t count = plugin_file_candidates(p->files, mount, name, loaded);
    bool rename_it[PLUGIN_FILE_CANDIDATES_MAX] = { false };
    size_t found = 0;

    cJSON* paths = cJSON_AddArrayToObject(response, "paths");
    bool ok = paths != NULL;
    for (size_t i = 0; ok && i < count; i++) {
        char* off = p->off;
        if (!plugin_file_swap_ext(off, sizeof(p->off), files[i], JSON_EXT, PLUGIN_FILE_OFF)) continue;

        plugin_remove_action_t action = plugin_file_remove_action(_exists(files[i]), _exists(off));
        if (action == PLUGIN_REMOVE_NONE) continue;
        rename_it[i] = action == PLUGIN_REMOVE_RENAME;
        found++;
        ok = cJSON_AddItemToArray(paths, cJSON_CreateString(off + strlen(mount)));
    }
    ok = ok && cJSON_AddBoolToObject(response, "removed", found > 0) != NULL &&
         cJSON_AddBoolToObject(response, "restartNeeded", found > 0 && loaded != NULL) != NULL;
    if (!ok) {
        cJSON_DeleteItemFromObject(response, "paths");
        cJSON_DeleteItemFromObject(response, "removed");
        return _fail(response, "Out of memory", "no_memory");
    }
    if (found == 0) {
        cJSON_DeleteItemFromObject(response, "paths");
        cJSON_DeleteItemFromObject(response, "restartNeeded");
        return _fail(response, "No plugin file of this name on the SD card", "not_found");
    }

    // An upload of this plugin would bring the file back when it finishes. Ignoring case, as FAT
    // does: an upload of "foo" writes the file that removing "Foo" turns off.
    if (install.active && !strcasecmp(install.name, name)) _abandon();

    size_t renamed = 0;
    for (size_t i = 0; i < count; i++) {
        // Gone already: another spelling of a path renamed above.
        if (!rename_it[i] || !_exists(files[i])) continue;
        char* off = p->off;
        char* prev = p->prev;
        plugin_file_swap_ext(off, sizeof(p->off), files[i], JSON_EXT, PLUGIN_FILE_OFF);
        plugin_file_swap_ext(prev, sizeof(p->prev), files[i], JSON_EXT, PLUGIN_FILE_PREV);

        // FAT cannot rename onto a file: a plugin.off from an earlier removal makes way. The
        // plugin.prev goes after the rename; the boot leaves it alone next to a plugin.off.
        unlink(off);
        if (rename(files[i], off) != 0) {
            ESP_LOGE(TAG, "Could not rename %s to %s", files[i], off);
            cJSON_DeleteItemFromObject(response, "paths");
            cJSON_DeleteItemFromObject(response, "removed");
            cJSON_DeleteItemFromObject(response, "restartNeeded");
            return _fail(response, "Writing to the SD card failed", "write_failed");
        }
        unlink(prev);
        renamed++;
        ESP_LOGI(TAG, "Plugin %s removed: %s is now %s", name, files[i], off);
    }

    if (renamed > 0) {
        if (loaded != NULL) {
            ui_toast("%s\n%s\n%s", _("Plugin removed:"), name, _("Restart to unload it."));
        } else {
            ui_toast("%s\n%s", _("Plugin removed:"), name);
        }
    }
    return CMD_OK;
}

static command_err_t
cmd_plugin_remove(cJSON* command, cJSON* response, websocket_client_t* client) {
    cJSON* name_item = cJSON_IsObject(command) ? cJSON_GetObjectItem(command, "name") : NULL;
    const char* name = cJSON_IsString(name_item) ? name_item->valuestring : NULL;

    if (!transfer_valid_plugin_name(name)) {
        return _fail(
            response, "name must be 1 to 32 letters, digits, '-' or '_', as in the plugin's \"name\"",
            "invalid_argument"
        );
    }
    if (cJSON_AddStringToObject(response, "name", name) == NULL) {
        return _fail(response, "Out of memory", "no_memory");
    }
    if (_refused(response)) return CMD_FAIL;

    remove_paths_t* paths = malloc(sizeof(*paths));
    if (paths == NULL) return _fail(response, "Out of memory", "no_memory");
    command_err_t err = _plugin_remove(response, name, paths);
    free(paths);
    return err;
}

static const websocket_command_t cmd_plugin_remove_s = {
    .command = "pluginRemove",
    .func = &cmd_plugin_remove,
};

void api_register_plugins(void) {
    websocket_register_command(&cmd_plugin_install_s);
    websocket_register_command(&cmd_plugin_remove_s);
}
