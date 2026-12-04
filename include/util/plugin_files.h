#ifndef __util__plugin_files_h
#define __util__plugin_files_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

/**
 * Names of a plugin's files on the SD card, for pluginInstall, pluginRemove and the boot loader.
 * No dependencies, so the native tests build this file as it is.
 *
 *   plugin.json  the plugin; the only name the loader reads (or <file>.json in /plugins itself)
 *   plugin.prev  the old file while an install swaps in a new one; put back at boot if the
 *                swap was cut short and plugin.json is missing
 *   plugin.off   a plugin turned off by pluginRemove; never read, never deleted by a remove
 *
 * A plugin.off means the plugin was removed, so a plugin.prev next to it is never put back.
 */

#define PLUGIN_FILE_JSON ".json"
#define PLUGIN_FILE_PREV ".prev"
#define PLUGIN_FILE_OFF ".off"

// Longest path built here, terminator included.
#define PLUGIN_FILE_PATH_MAX 128

// The loaded file, /plugins/<name>/plugin.json and /plugins/<name>.json.
#define PLUGIN_FILE_CANDIDATES_MAX 3

/**
 * `path` with its ending `from` replaced by `to`, into `out` (`size` bytes).
 * @return false if `path` does not end in `from` (with something before it) or the result does
 *         not fit; `out` is then left empty.
 */
bool plugin_file_swap_ext(char* out, size_t size, const char* path, const char* from, const char* to);

/**
 * Where a plugin called `name` may have its file: the file it was loaded from (`loaded`, may be
 * NULL; skipped unless it ends in ".json"), then <mount>/plugins/<name>/plugin.json and
 * <mount>/plugins/<name>.json, without repeats (compared ignoring case, as FAT does). `name` must already be valid
 * (transfer_valid_plugin_name).
 * @return the number of paths written to `out`.
 */
size_t plugin_file_candidates(
    char out[PLUGIN_FILE_CANDIDATES_MAX][PLUGIN_FILE_PATH_MAX], const char* mount,
    const char* name, const char* loaded
);

/** Whether the boot loader puts plugin.prev back as plugin.json. */
bool plugin_file_restore_prev(bool json_exists, bool prev_exists, bool off_exists);

typedef enum {
    PLUGIN_REMOVE_RENAME,  // plugin.json is there: rename it to plugin.off
    PLUGIN_REMOVE_ALREADY, // only plugin.off is there: removed before, nothing to do
    PLUGIN_REMOVE_NONE,    // neither is there
} plugin_remove_action_t;

plugin_remove_action_t plugin_file_remove_action(bool json_exists, bool off_exists);

#ifdef __cplusplus
}
#endif

#endif
