#include "util/config_recovery.h"
#include <string.h>

config_recovery_t config_recovery_plan(config_load_result_t main_result, bool bak_exists) {
    config_recovery_t plan = { false, false };
    if (main_result == CONFIG_LOAD_OK || !bak_exists) return plan;
    plan.load_bak = true;
    // A file that could not be read may be fine (a card error): it is left where it is, and the
    // next save keeps it as the backup.
    plan.set_aside = main_result == CONFIG_LOAD_CORRUPT;
    return plan;
}

config_load_result_t config_recovery_size_check(long size) {
    if (size < 0) return CONFIG_LOAD_ERROR;
    if (size == 0) return CONFIG_LOAD_CORRUPT;
    return CONFIG_LOAD_OK;
}

bool config_recovery_path(char* out, size_t size, const char* path, const char* suffix) {
    if (size == 0) return false;
    size_t len = strlen(path), add = strlen(suffix);
    if (len + add >= size) {
        out[0] = '\0';
        return false;
    }
    memcpy(out, path, len);
    memcpy(out + len, suffix, add + 1);
    return true;
}
