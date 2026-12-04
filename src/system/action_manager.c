#include "system/action_manager.h"
#include "update_mode.h"
#include "../../lib/mt-actions/include/mt_actions.h"
#include "actions/index.h"
#include "cJSON.h"
#include "eom-hal.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "nvs.h"
#include "system/event_manager.h"
#include "ui/toast.h"
#include "util/json_scan.h"
#include "util/list.h"
#include "util/plugin_files.h"
#include "util/i18n.h"
#include "util/strcase.h"
#include "util/transfer.h"
#include <ctype.h>
#include <dirent.h>
#include <esp_log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const char* TAG = "system:action_manager";

typedef struct {
    mta_plugin_t* plugin;
    mta_scope_t* scope; // NULL for ble_driver plugins (scope is per-instance)
    char* path;         // the file it was loaded from
} plugin_entry_t;

static list_t _plugins = LIST_DEFAULT();

#define PLUGIN_DIR "plugins"
#define PLUGINCFG_DIR "plugincfg"

/**
 * An install sets the old plugin.json aside as plugin.prev while the new one takes its place
 * (src/api/plugins.c). A power cut between the two renames leaves only plugin.prev: put it back,
 * so the plugin that was installed before still loads. Not if there is a plugin.off: the plugin
 * was removed (pluginRemove), and a plugin.prev left beside it must not bring it back.
 */
static void restore_previous(const char* file) {
    // On the heap, as long as the path needs: a long folder name (up to 255 characters on FAT)
    // must not skip the restore.
    size_t size = strlen(file) + 1;
    char* prev = malloc(size);
    char* off = malloc(size);
    struct stat st;

    if (prev == NULL || off == NULL ||
        !plugin_file_swap_ext(prev, size, file, PLUGIN_FILE_JSON, PLUGIN_FILE_PREV) ||
        !plugin_file_swap_ext(off, size, file, PLUGIN_FILE_JSON, PLUGIN_FILE_OFF)) {
        if (prev == NULL || off == NULL) ESP_LOGE(TAG, "Out of memory checking %s", file);
        free(prev);
        free(off);
        return;
    }
    bool json_exists = stat(file, &st) == 0;
    bool prev_exists = !json_exists && stat(prev, &st) == 0;
    bool off_exists = prev_exists && stat(off, &st) == 0;

    if (off_exists) {
        ESP_LOGW(TAG, "Not restoring %s: the plugin was removed (%s)", prev, off);
    } else if (plugin_file_restore_prev(json_exists, prev_exists, off_exists)) {
        if (rename(prev, file) == 0) {
            ESP_LOGW(TAG, "Restored %s from an install that did not finish", file);
        } else {
            ESP_LOGE(TAG, "Could not restore %s from %s", file, prev);
        }
    }
    free(prev);
    free(off);
}

/**
 * Start-up guard (util/plugin_files.h): an NVS entry names the plugin file being loaded, so that
 * the next boot knows if this one ended there. NVS, not the card: an NVS write is atomic, and a
 * file written to the card at a power cut can leave the FAT damaged. Cleared after every load,
 * failed or not; a load that fails without crashing is not the guard's business.
 */
#define GUARD_NVS_NAMESPACE "eom_boot"
#define GUARD_NVS_KEY "plugin_load"

typedef struct {
    uint8_t count;
    char path[PLUGIN_FILE_PATH_MAX];
} guard_entry_t;

static nvs_handle_t _guard_nvs = 0;
static guard_entry_t _guard_last;               // what the last boot left; count 0 if nothing
static char _skipped_path[PLUGIN_FILE_PATH_MAX]; // turned off at this boot, "" if none
static const char* _skipped_reason = NULL;
static bool _skipped_off = false;

static void guard_clear(void);

static void guard_set(const char* path) {
    if (!_guard_nvs) return;
    if (strlen(path) >= sizeof(((guard_entry_t*)0)->path)) {
        // A shortened path would name another file, or none. This plugin goes unguarded, and the
        // entry of the one before goes, so that a crash here is not put down to that one.
        ESP_LOGW(TAG, "Start-up guard: path too long, not guarded: %s", path);
        guard_clear();
        return;
    }
    guard_entry_t entry = { 0 };
    entry.count = plugin_guard_next_count(
        path, _guard_last.count > 0 ? _guard_last.path : NULL, _guard_last.count
    );
    strlcpy(entry.path, path, sizeof(entry.path));
    if (nvs_set_blob(_guard_nvs, GUARD_NVS_KEY, &entry, sizeof(entry)) != ESP_OK ||
        nvs_commit(_guard_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Start-up guard: could not note %s", path);
    }
}

static void guard_clear(void) {
    if (!_guard_nvs) return;
    if (nvs_erase_key(_guard_nvs, GUARD_NVS_KEY) == ESP_OK) nvs_commit(_guard_nvs);
}

typedef enum { GUARD_OFF_RENAMED, GUARD_OFF_GONE, GUARD_OFF_FAILED } guard_off_t;

// The file the last boot ended in turned off: renamed to .off as pluginRemove does.
static guard_off_t guard_turn_off(const char* file) {
    char off[PLUGIN_FILE_PATH_MAX], prev[PLUGIN_FILE_PATH_MAX];
    struct stat st;
    if (!plugin_file_swap_ext(off, sizeof(off), file, PLUGIN_FILE_JSON, PLUGIN_FILE_OFF) ||
        !plugin_file_swap_ext(prev, sizeof(prev), file, PLUGIN_FILE_JSON, PLUGIN_FILE_PREV)) {
        return GUARD_OFF_FAILED;
    }
    if (stat(file, &st) != 0) return GUARD_OFF_GONE;
    // FAT cannot rename onto a file. The plugin.prev goes too, so the boot cannot put it back.
    unlink(off);
    if (rename(file, off) != 0) return GUARD_OFF_FAILED;
    unlink(prev);
    return GUARD_OFF_RENAMED;
}

static void guard_check(void) {
    _guard_last.count = 0;
    if (nvs_open(GUARD_NVS_NAMESPACE, NVS_READWRITE, &_guard_nvs) != ESP_OK) {
        ESP_LOGW(TAG, "Start-up guard off: NVS not available");
        _guard_nvs = 0;
        return;
    }
    size_t size = sizeof(_guard_last);
    if (nvs_get_blob(_guard_nvs, GUARD_NVS_KEY, &_guard_last, &size) != ESP_OK ||
        size != sizeof(_guard_last)) {
        _guard_last.count = 0;
        return;
    }
    _guard_last.path[sizeof(_guard_last.path) - 1] = '\0';

    esp_reset_reason_t reset = esp_reset_reason();
    bool crashed = reset == ESP_RST_PANIC || reset == ESP_RST_INT_WDT ||
                   reset == ESP_RST_TASK_WDT || reset == ESP_RST_WDT;
    plugin_guard_action_t action = plugin_guard_action(
        _guard_last.path, eom_hal_get_sd_mount_point(), crashed, _guard_last.count
    );

    if (action == PLUGIN_GUARD_RETRY) {
        ESP_LOGW(
            TAG, "The last boot was switched off while loading %s; loading it again", _guard_last.path
        );
        return;
    }
    guard_clear();
    if (action != PLUGIN_GUARD_DISABLE) {
        _guard_last.count = 0;
        return;
    }

    guard_off_t off = guard_turn_off(_guard_last.path);
    if (off == GUARD_OFF_GONE) {
        ESP_LOGW(TAG, "The last boot ended while loading %s, which is gone now", _guard_last.path);
        _guard_last.count = 0;
        return;
    }
    strlcpy(_skipped_path, _guard_last.path, sizeof(_skipped_path));
    _skipped_reason = crashed ? "crash" : "powerOff";
    _skipped_off = off == GUARD_OFF_RENAMED;
    _guard_last.count = 0;
    ESP_LOGE(
        TAG,
        "The last boot %s while loading %s (reset reason %d): %s",
        crashed ? "crashed" : "was switched off twice",
        _skipped_path,
        (int)reset,
        _skipped_off ? "renamed to .off, not loaded" : "could not rename it, not loaded"
    );
    const char* shown = _skipped_path + strlen(eom_hal_get_sd_mount_point()) + strlen("/plugins/");
    ui_toast(
        "%s\n%s\n%s",
        _("Boot failed in plugin:"),
        shown,
        _skipped_off ? _("Turned off.") : _("Skipped.")
    );
}

const char* action_manager_get_skipped_plugin(const char** reason, bool* turned_off) {
    if (_skipped_path[0] == '\0') return NULL;
    if (reason) *reason = _skipped_reason;
    if (turned_off) *turned_off = _skipped_off;
    return _skipped_path;
}

static void load_guarded(const char* file) {
    // Turned off at this boot but still there: the rename failed.
    if (_skipped_path[0] != '\0' && !strcmp(file, _skipped_path)) return;
    guard_set(file);
    action_manager_load_plugin(file);
    guard_clear();
}

void action_manager_load_all_plugins(void) {
    DIR* d;
    struct dirent* dir;
    char* path = NULL;
    asiprintf(&path, "%s/%s", eom_hal_get_sd_mount_point(), PLUGIN_DIR);
    if (path == NULL) return;

    guard_check();
    d = opendir(path);

    if (d) {
        while ((dir = readdir(d)) != NULL) {
            // Flat file: /plugins/foo.json
            if (dir->d_type == DT_REG && !strcmp(dir->d_name + strlen(dir->d_name) - 5, ".json") &&
                dir->d_name[0] != '.') {
                char* file = NULL;
                asiprintf(&file, "%s/%s", path, dir->d_name);
                if (file == NULL) break;

                load_guarded(file);
                free(file);
            }

            // Named subfolder: /plugins/foo/plugin.json
            if (dir->d_type == DT_DIR && dir->d_name[0] != '.') {
                char* file = NULL;
                asiprintf(&file, "%s/%s/plugin.json", path, dir->d_name);
                if (file != NULL) {
                    restore_previous(file);
                    FILE* probe = fopen(file, "r");
                    if (probe != NULL) {
                        fclose(probe);
                        load_guarded(file);
                    }
                    free(file);
                }
            }
        }

        closedir(d);
    }

    // Also an entry for a file that is gone now: nothing to blame at the next boot. But a file
    // that could not be turned off stays noted as if switched off twice, so that every start
    // skips it and tries the rename again, instead of crashing every other start.
    guard_clear();
    if (_skipped_path[0] != '\0' && !_skipped_off && _guard_nvs) {
        guard_entry_t entry = { .count = PLUGIN_GUARD_POWER_OFFS };
        strlcpy(entry.path, _skipped_path, sizeof(entry.path));
        if (nvs_set_blob(_guard_nvs, GUARD_NVS_KEY, &entry, sizeof(entry)) == ESP_OK) {
            nvs_commit(_guard_nvs);
        }
    }
    if (_guard_nvs) nvs_close(_guard_nvs);
    _guard_nvs = 0;
    free(path);
}

void action_manager_load_plugin(const char* path) {
    ESP_LOGI(TAG, "Loading plugin: %s", path);
    long fsize;
    size_t result;
    char* buffer = NULL;
    cJSON* plugin_json = NULL;
    FILE* f = fopen(path, "r");

    if (!f) {
        ESP_LOGE(TAG, "Failed to open plugin file: %s", path);
        return;
    }

    fseek(f, 0, SEEK_END);
    fsize = ftell(f);
    rewind(f);

    // ftell gives -1 if the size could not be read: the buffer and the read below must not be
    // sized from that.
    if (fsize < 0) {
        ESP_LOGE(TAG, "Failed to read the size of plugin file: %s", path);
        goto cleanup;
    }

    buffer = (char*)malloc(fsize + 1);

    if (!buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for plugin file buffer: %s", path);
        goto cleanup;
    }

    result = fread(buffer, 1, fsize, f);
    buffer[fsize] = '\0';

    // The file is not needed again. Closed here, its read buffer is not held while the plugin is
    // parsed and loaded (the point of least free memory), and it is not open at the same time
    // as the settings file below.
    fclose(f);
    f = NULL;

    if (result != fsize) {
        ESP_LOGE(TAG, "Failed to read entire plugin file: %s", path);
        goto cleanup;
    }

    // An upload deeper than this is refused, but a file copied onto the card is not checked
    // there. cJSON recurses once per level, on the stack of the task that loads plugins.
    int depth = json_scan_depth(buffer, fsize);
    if (depth > TRANSFER_PLUGIN_MAX_DEPTH) {
        ESP_LOGE(
            TAG,
            "Plugin file nested %d levels deep, at most %d: not loaded: %s",
            depth,
            TRANSFER_PLUGIN_MAX_DEPTH,
            path
        );
        goto cleanup;
    }

    plugin_json = cJSON_ParseWithLength(buffer, fsize);

    if (plugin_json == NULL) {
        ESP_LOGE(TAG, "Failed to parse plugin JSON: %s", path);
        const char* error_ptr = cJSON_GetErrorPtr();
        if (error_ptr) {
            ESP_LOGE(TAG, "Error before: %s", error_ptr);
        }
        goto cleanup;
    }

    // Everything mta_load_plugin needs is duplicated out of buffer via cJSON
    // already; drop it now instead of holding it until cleanup so it isn't
    // resident alongside the cJSON tree during parsing.
    free(buffer);
    buffer = NULL;

    mta_plugin_t* plugin = NULL;
    mta_load_plugin(&plugin, plugin_json);

    // mta_load_plugin has fully copied what it needs out of the cJSON tree
    // (including duplicating the config schema); free it now rather than
    // keeping it resident through the config-file read and duplicate check.
    cJSON_Delete(plugin_json);
    plugin_json = NULL;

    if (plugin == NULL) {
        ESP_LOGE(TAG, "Failed to load plugin: %s", path);
        goto cleanup;
    }

    // Load user config from /plugincfg/<name>.json
    const char* plugin_name = mta_plugin_get_name(plugin);
    cJSON* user_config = NULL;

    if (plugin_name) {
        char* config_path = NULL;
        asiprintf(
            &config_path, "%s/%s/%s.json", eom_hal_get_sd_mount_point(), PLUGINCFG_DIR, plugin_name
        );

        if (config_path) {
            FILE* cfg_file = fopen(config_path, "r");
            if (cfg_file) {
                fseek(cfg_file, 0, SEEK_END);
                long cfg_size = ftell(cfg_file);
                rewind(cfg_file);

                char* cfg_buffer = cfg_size >= 0 ? (char*)malloc(cfg_size + 1) : NULL;
                if (cfg_buffer) {
                    size_t cfg_read = fread(cfg_buffer, 1, cfg_size, cfg_file);
                    cfg_buffer[cfg_size] = '\0';

                    if (cfg_read == cfg_size) {
                        user_config = cJSON_ParseWithLength(cfg_buffer, cfg_size);
                    }

                    free(cfg_buffer);
                }

                fclose(cfg_file);
            }

            free(config_path);
        }
    }

    mta_plugin_set_config(plugin, user_config);
    if (user_config) cJSON_Delete(user_config);

    // Reject duplicate plugin names (e.g. both flat file and subfolder present). On the paths
    // that drop the plugin, mta_plugin_free releases what it holds and free() the struct itself,
    // as mt-actions does when a load fails (load_abandon).
    if (plugin_name && action_manager_find_plugin(plugin_name)) {
        ESP_LOGW(TAG, "Plugin '%s' already loaded, skipping duplicate from: %s", plugin_name, path);
        mta_plugin_free(plugin);
        free(plugin);
        goto cleanup;
    }

    plugin_entry_t* entry = malloc(sizeof(plugin_entry_t));

    if (!entry) {
        ESP_LOGE(
            TAG,
            "Failed to allocate (%zu) memory for plugin entry: %s",
            sizeof(plugin_entry_t),
            path
        );
        ESP_LOGE(TAG, "Free memory: %zu", esp_get_free_heap_size());
        ESP_LOGE(
            TAG, "Largest free block: %zu", heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)
        );
        mta_plugin_free(plugin);
        free(plugin);
        goto cleanup;
    }

    entry->plugin = plugin;
    entry->scope = NULL;
    entry->path = strdup(path);

    if (entry->path == NULL) {
        ESP_LOGE(TAG, "Out of memory for the path of plugin: %s", path);
        mta_plugin_free(plugin);
        free(plugin);
        free(entry);
        goto cleanup;
    }

    const char* plugin_type = mta_plugin_get_type(plugin);

    if (!plugin_type || strcmp(plugin_type, "ble_driver") != 0) {
        entry->scope = mta_scope_create();
        if (entry->scope) {
            mta_init_scope_from_plugin_vars(plugin, entry->scope);
        }
    }

    list_add(&_plugins, (void*)entry);
    ESP_LOGI(TAG, "Plugin '%s' loaded successfully from: %s", plugin_name, path);
    ESP_LOGI(
        TAG,
        "Heap after loading '%s': free %u, lowest since boot %u",
        plugin_name,
        esp_get_free_heap_size(),
        esp_get_minimum_free_heap_size()
    );

cleanup:
    cJSON_Delete(plugin_json);
    free(buffer);
    if (f) fclose(f);
}

void action_manager_dispatch_event(const char* event, int arg) {
    if (update_mode_active() || strncmp("EVT_", event, 4)) return;

    // evt_name will hold the string representation of the event name in snake_case.
    // This runs for every event, the main loop's tick included, so the name is built on the
    // stack: the firmware's own names fit (the longest is 14 characters). A longer one gets a
    // heap block.
    size_t evt_name_len = strlen(event + 4);
    char evt_name_buf[32];
    char* evt_name = evt_name_buf;

    if (evt_name_len >= sizeof(evt_name_buf)) {
        evt_name = (char*)malloc(evt_name_len + 1);
        if (evt_name == NULL) return;
    }

    for (size_t i = 0; i < evt_name_len; i++) {
        evt_name[i] = tolower((unsigned char)(event[4 + i]));
    }

    evt_name[evt_name_len] = '\0';

    plugin_entry_t* entry = NULL;

    list_foreach(_plugins, entry) {
        const char* type = mta_plugin_get_type(entry->plugin);
        if (type && strcmp(type, "ble_driver") == 0) continue;

        ESP_LOGD(
            TAG,
            "Dispatching event '%s' to plugin '%s' with: arg=%d",
            evt_name,
            mta_plugin_get_name(entry->plugin),
            arg
        );

        mta_event_invoke_with_args_scope(
            entry->plugin,
            evt_name,
            (mta_arg_t[]){ { .type = MTA_ARG_INT, .val.i = (arg) } },
            1,
            entry->scope,
            NULL
        );
    }

    if (evt_name != evt_name_buf) free(evt_name);
}

void action_manager_event_handler(
    const char* event,
    EVENT_HANDLER_ARG_TYPE event_arg_ptr,
    int event_arg_int,
    EVENT_HANDLER_ARG_TYPE handler_arg
) {
    action_manager_dispatch_event(event, event_arg_int);
}

static void action_manager_error_reporter(
    mta_plugin_t* plugin, const char* msg, int kind_int, void* user_data
) {
    (void)user_data;
    const char* plugin_name = plugin ? mta_plugin_get_name(plugin) : NULL;
    const char* kind_str = mta_runtime_error_kind_str((mta_runtime_error_kind_t)kind_int);

    ESP_LOGE(TAG, "[%s] %s: %s", plugin_name ? plugin_name : "?", kind_str, msg);
    ui_toast("Plugin error (%s)\n%s", plugin_name ? plugin_name : "?", msg);
}

void action_manager_init(void) {
    ESP_LOGI(TAG, "Initializing action manager...");

    mta_init_builtins();
    actions_register_all();

    mta_set_error_reporter(action_manager_error_reporter, NULL);
    mta_set_config_save_handler(action_manager_save_plugin_config, NULL);

    event_manager_register_handler(EVT_ALL, action_manager_event_handler, NULL);

    ESP_LOGI(TAG, "Action manager initialized");
}

size_t action_manager_get_plugin_count(void) {
    size_t count = 0;
    list_node_t* node = _plugins._first;
    while (node) {
        count++;
        node = node->next;
    }
    return count;
}

mta_plugin_t* action_manager_get_plugin(size_t index) {
    size_t i = 0;
    list_node_t* node = _plugins._first;

    while (node) {
        if (i == index) {
            plugin_entry_t* entry = (plugin_entry_t*)node->data;
            return entry ? entry->plugin : NULL;
        }

        i++;
        node = node->next;
    }

    return NULL;
}

mta_plugin_t* action_manager_find_plugin(const char* name) {
    if (!name) return NULL;
    plugin_entry_t* entry = NULL;

    list_foreach(_plugins, entry) {
        const char* plugin_name = mta_plugin_get_name(entry->plugin);
        if (plugin_name && strcmp(plugin_name, name) == 0) return entry->plugin;
    }

    return NULL;
}

const char* action_manager_get_plugin_path(const char* name) {
    if (!name) return NULL;
    plugin_entry_t* entry = NULL;

    list_foreach(_plugins, entry) {
        const char* plugin_name = mta_plugin_get_name(entry->plugin);
        // Ignoring case, as FAT does: "Foo" and "foo" have the same files.
        if (plugin_name && strcasecmp(plugin_name, name) == 0) return entry->path;
    }

    return NULL;
}

int action_manager_invoke_plugin_event(mta_plugin_t* plugin, const char* event, int arg) {
    plugin_entry_t* entry = NULL;

    list_foreach(_plugins, entry) {
        if (entry->plugin != plugin) continue;
        if (entry->scope == NULL) return -2;

        return mta_event_invoke_with_args_scope(
            plugin,
            event,
            (mta_arg_t[]){ { .type = MTA_ARG_INT, .val.i = arg } },
            1,
            entry->scope,
            NULL
        );
    }

    return -2;
}

bool action_manager_save_plugin_config(mta_plugin_t* plugin, void* user_data) {
    if (!plugin) return false;

    const char* plugin_name = mta_plugin_get_name(plugin);
    if (!plugin_name) return false;

    cJSON* config_json = mta_plugin_serialize_config(plugin);
    if (!config_json) return false;

    // Ensure the plugincfg directory exists
    char* dir_path = NULL;
    asiprintf(&dir_path, "%s/%s", eom_hal_get_sd_mount_point(), PLUGINCFG_DIR);

    if (dir_path) {
        mkdir(dir_path, 0755);
        free(dir_path);
    }

    char* config_path = NULL;
    asiprintf(
        &config_path, "%s/%s/%s.json", eom_hal_get_sd_mount_point(), PLUGINCFG_DIR, plugin_name
    );

    bool success = false;
    if (config_path) {
        FILE* f = fopen(config_path, "w");

        if (f) {
            char* json_str = cJSON_PrintUnformatted(config_json);
            if (json_str) {
                fputs(json_str, f);
                success = true;
                free(json_str);
            }
            fclose(f);
        }

        free(config_path);
    }

    cJSON_Delete(config_json);
    return success;
}