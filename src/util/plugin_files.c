#include "util/plugin_files.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

bool plugin_file_swap_ext(char* out, size_t size, const char* path, const char* from, const char* to) {
    size_t len = strlen(path), from_len = strlen(from), to_len = strlen(to);
    if (size > 0) out[0] = '\0';
    if (len <= from_len || strcmp(path + len - from_len, from) != 0) return false;

    size_t stem = len - from_len;
    if (stem + to_len + 1 > size) return false;
    memcpy(out, path, stem);
    memcpy(out + stem, to, to_len + 1);
    return true;
}

static size_t _add(
    char out[PLUGIN_FILE_CANDIDATES_MAX][PLUGIN_FILE_PATH_MAX], size_t count, const char* path
) {
    // FAT ignores case: two spellings of one path are one file.
    for (size_t i = 0; i < count; i++) {
        if (!strcasecmp(out[i], path)) return count;
    }
    strcpy(out[count], path);
    return count + 1;
}

size_t plugin_file_candidates(
    char out[PLUGIN_FILE_CANDIDATES_MAX][PLUGIN_FILE_PATH_MAX], const char* mount,
    const char* name, const char* loaded
) {
    char path[PLUGIN_FILE_PATH_MAX];
    size_t count = 0;

    // Only a file that can take another ending in place of ".json" within the limit.
    if (loaded != NULL &&
        plugin_file_swap_ext(path, sizeof(path), loaded, PLUGIN_FILE_JSON, PLUGIN_FILE_PREV)) {
        count = _add(out, count, loaded);
    }

    int n = snprintf(path, sizeof(path), "%s/plugins/%s/plugin.json", mount, name);
    if (n > 0 && n < (int)sizeof(path)) count = _add(out, count, path);

    n = snprintf(path, sizeof(path), "%s/plugins/%s.json", mount, name);
    if (n > 0 && n < (int)sizeof(path)) count = _add(out, count, path);

    return count;
}

bool plugin_file_restore_prev(bool json_exists, bool prev_exists, bool off_exists) {
    return !json_exists && prev_exists && !off_exists;
}

plugin_remove_action_t plugin_file_remove_action(bool json_exists, bool off_exists) {
    if (json_exists) return PLUGIN_REMOVE_RENAME;
    return off_exists ? PLUGIN_REMOVE_ALREADY : PLUGIN_REMOVE_NONE;
}

plugin_guard_action_t
plugin_guard_action(const char* path, const char* mount, bool crashed, unsigned count) {
    if (path == NULL || mount == NULL) return PLUGIN_GUARD_NONE;
    size_t mount_len = strlen(mount), len = strlen(path), json_len = strlen(PLUGIN_FILE_JSON);
    static const char dir[] = "/plugins/";

    // Only a file the loader reads: never rename anything else on the card.
    if (len >= PLUGIN_FILE_PATH_MAX || strncmp(path, mount, mount_len) != 0 ||
        strncmp(path + mount_len, dir, sizeof(dir) - 1) != 0 ||
        len <= mount_len + sizeof(dir) - 1 + json_len ||
        strcmp(path + len - json_len, PLUGIN_FILE_JSON) != 0 || strstr(path, "/..") != NULL) {
        return PLUGIN_GUARD_NONE;
    }
    if (crashed || count >= PLUGIN_GUARD_POWER_OFFS) return PLUGIN_GUARD_DISABLE;
    return PLUGIN_GUARD_RETRY;
}

unsigned plugin_guard_next_count(const char* path, const char* last_path, unsigned last_count) {
    if (last_path == NULL || strcmp(path, last_path) != 0) return 1;
    return last_count < PLUGIN_GUARD_POWER_OFFS ? last_count + 1 : PLUGIN_GUARD_POWER_OFFS;
}
