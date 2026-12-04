#include "util/config_rename.h"
#include "esp_log.h"
#include <stddef.h>

static const char* TAG = "config_rename";

// Old name first. The value types match (number to number, bool to bool).
static const struct {
    const char* old_key;
    const char* new_key;
} renamed_keys[] = {
    { "arousal_peak_gate", "arousal_peak_min_amplitude" },
    { "arousal_trough_relax_s", "arousal_drift_follow_s" },
    { "arousal_count_rising", "arousal_early_stop" },
    { "od_rebaseline_ms", "od_auto_rezero_ms" },
    { "od_rebaseline_all_states", "od_auto_rezero_before_orgasm" },
};

int config_rename_old_keys(cJSON* root) {
    if (!cJSON_IsObject(root)) return 0;

    int moved = 0;
    for (size_t i = 0; i < sizeof(renamed_keys) / sizeof(renamed_keys[0]); i++) {
        const char* old_key = renamed_keys[i].old_key;
        const char* new_key = renamed_keys[i].new_key;
        if (!cJSON_HasObjectItem(root, old_key)) continue;

        if (cJSON_HasObjectItem(root, new_key)) {
            cJSON_DeleteItemFromObject(root, old_key);
            continue;
        }

        cJSON* item = cJSON_DetachItemFromObject(root, old_key);
        if (item == NULL) continue;
        if (!cJSON_AddItemToObject(root, new_key, item)) {
            cJSON_Delete(item);
            continue;
        }
        ESP_LOGI(TAG, "%s is now %s, value kept", old_key, new_key);
        moved++;
    }
    return moved;
}
