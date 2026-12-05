#ifndef __util__config_recovery_h
#define __util__config_recovery_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

/**
 * What the device does at start-up when its settings file cannot be used. Kept apart from
 * src/config_defs.c so that it has no device dependencies and is covered by the native tests
 * (test/test_native/test_config_recovery.c).
 *
 * A save renames config.json to config.json.bak and then writes a new config.json. A restart or a
 * power cut between the two leaves no config.json; one during the write leaves it empty or cut
 * short. Without the backup the device would start on the defaults: Wi-Fi off, so off the network.
 */
typedef enum {
    CONFIG_LOAD_OK,
    // No such file.
    CONFIG_LOAD_MISSING,
    // There, but not settings (empty, cut short, not JSON).
    CONFIG_LOAD_CORRUPT,
    // Could not be read (card error, no memory).
    CONFIG_LOAD_ERROR,
} config_load_result_t;

typedef struct {
    // Load config.json.bak instead.
    bool load_bak;
    // Rename the unusable config.json to config.json.bad first: the next save would otherwise
    // make it the backup, in place of the good one.
    bool set_aside;
} config_recovery_t;

config_recovery_t config_recovery_plan(config_load_result_t main_result, bool bak_exists);

/**
 * What a settings file is by its size, before it is read: `size` is ftell() at its end (-1 if
 * that, or the seek before it, failed). CONFIG_LOAD_ERROR if the size could not be read (it may be
 * fine: a card error), CONFIG_LOAD_CORRUPT if it is empty (a save cut short), else CONFIG_LOAD_OK.
 */
config_load_result_t config_recovery_size_check(long size);

/** path + suffix into out (size bytes); false, and out empty, if it does not fit. */
bool config_recovery_path(char* out, size_t size, const char* path, const char* suffix);

#ifdef __cplusplus
}
#endif

#endif
