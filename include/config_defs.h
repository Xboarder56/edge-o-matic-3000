#ifndef __config_defs_h
#define __config_defs_h

#include "cJSON.h"
#include "config.h"
#include "esp_err.h"
#include "esp_log.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

enum _config_def_operation {
    // Get a config entry into the target JSON object or String (single key)
    CFG_GET,

    // Set a config entry from target JSON object (with defaults) or String (single key)
    CFG_SET,

    // Merge the target JSON object into the config, leaving missing entries alone
    CFG_MERGE
};

typedef enum migration_result {
    MIGRATION_COMPLETE,
    MIGRATION_NOT_RUN,
    MIGRATION_CURRENT,
    MIGRATION_ERR_TOO_NEW,
    MIGRATION_ERR_BAD_DATA
} migration_result_t;

#define START_MIGRATION()                                                                          \
    cJSON* root_version = cJSON_GetObjectItem(root, "$version");                                   \
    int current_version = root_version == NULL ? 0 : root_version->valueint;                       \
    if (current_version == SYSTEM_CONFIG_FILE_VERSION) return MIGRATION_NOT_RUN;                   \
    if (current_version > SYSTEM_CONFIG_FILE_VERSION) return MIGRATION_ERR_TOO_NEW;

#define MIGRATE(version)                                                                           \
    if (current_version < version) {                                                               \
        migration_result_t res = migrate_to_##version(root);                                       \
        if (res != MIGRATION_COMPLETE) return res;                                                 \
        current_version = version;                                                                 \
        cJSON_SetIntValue(root_version, version);                                                  \
    }

#define END_MIGRATION()                                                                            \
    if (current_version == SYSTEM_CONFIG_FILE_VERSION)                                             \
        return MIGRATION_COMPLETE;                                                                 \
    else                                                                                           \
        return MIGRATION_ERR_BAD_DATA;

#define CONFIG_DEFS                                                                                \
    bool _config_defs(                                                                             \
        enum _config_def_operation operation,                                                      \
        cJSON* root,                                                                               \
        config_t* cfg,                                                                             \
        const char* key,                                                                           \
        const char* in_val,                                                                        \
        char* out_val,                                                                             \
        size_t len,                                                                                \
        bool* restart_required                                                                     \
    )

// Type-checked value helpers used by the CFG_* macros (config_defs.c). Each returns false and
// logs a warning, leaving the destination unchanged, when the value has the wrong type or does not
// fit. A rejected value never crashes the device or leaves a string unterminated.
bool cfg_json_string(const cJSON* item, const char* name, char* dst, size_t size);
bool cfg_json_string_ptr(const cJSON* item, const char* name, char** dst, const char* default_ptr);
bool cfg_json_int(const cJSON* item, const char* name, int* out);
bool cfg_json_bool(const cJSON* item, const char* name, bool* out);
bool cfg_set_string(const char* in, const char* name, char* dst, size_t size);
bool cfg_set_string_ptr(const char* in, const char* name, char** dst, const char* default_ptr);
bool cfg_parse_int(const char* in, const char* name, int* out);
void cfg_reset_string_ptr(char** dst, const char* default_ptr);
/** Logs a value that does not fit its field's type and returns false. */
bool cfg_reject_range(const char* name, int value);

// In CFG_SET from JSON, a missing or rejected key takes its default; CFG_MERGE leaves it alone.
#define CFG_JSON_ITEM(name)                                                                        \
    cJSON* item = cJSON_GetObjectItem(root, #name);                                                \
    bool use_default = item == NULL && operation == CFG_SET;

#define CFG_STRING(name, default)                                                                  \
    {                                                                                              \
        if (root != NULL) {                                                                        \
            if (operation == CFG_SET || operation == CFG_MERGE) {                                  \
                CFG_JSON_ITEM(name)                                                                \
                if (item != NULL && !cfg_json_string(item, #name, cfg->name, sizeof(cfg->name)))   \
                    use_default = operation == CFG_SET;                                            \
                if (use_default) strlcpy(cfg->name, default, sizeof(cfg->name));                   \
            } else {                                                                               \
                cJSON_AddStringToObject(root, #name, cfg->name);                                   \
            }                                                                                      \
        } else if (key != NULL && !strcasecmp(key, #name)) {                                       \
            if (operation == CFG_GET) {                                                            \
                if (out_val != NULL) strlcpy(out_val, cfg->name, len);                             \
            } else if (in_val != NULL) {                                                           \
                cfg_set_string(in_val, #name, cfg->name, sizeof(cfg->name));                       \
            }                                                                                      \
            return true;                                                                           \
        } else {                                                                                   \
            if (operation == CFG_SET && key == NULL) {                                             \
                strlcpy(cfg->name, default, sizeof(cfg->name));                                    \
            }                                                                                      \
        }                                                                                          \
    }

#define CFG_STRING_PTR(name, default)                                                              \
    {                                                                                              \
        if (root != NULL) {                                                                        \
            if (operation == CFG_SET || operation == CFG_MERGE) {                                  \
                CFG_JSON_ITEM(name)                                                                \
                if (item != NULL && !cfg_json_string_ptr(item, #name, &cfg->name, default))        \
                    use_default = operation == CFG_SET;                                            \
                if (use_default) cfg_reset_string_ptr(&cfg->name, default);                        \
            } else {                                                                               \
                cJSON_AddStringToObject(root, #name, cfg->name);                                   \
            }                                                                                      \
        } else if (key != NULL && !strcasecmp(key, #name)) {                                       \
            if (operation == CFG_GET) {                                                            \
                if (out_val != NULL) strlcpy(out_val, cfg->name ? cfg->name : "", len);            \
            } else if (in_val != NULL) {                                                           \
                cfg_set_string_ptr(in_val, #name, &cfg->name, default);                            \
            }                                                                                      \
            return true;                                                                           \
        } else {                                                                                   \
            if (operation == CFG_SET && key == NULL) {                                             \
                cfg_reset_string_ptr(&cfg->name, default);                                         \
            }                                                                                      \
        }                                                                                          \
    }

// Assign an int to a numeric or enum field only if it fits the field's type (e.g. 0-255 for
// uint8_t); otherwise log and leave the field unchanged. Evaluates to true when assigned.
#define CFG_ASSIGN_INT(name, value)                                                                \
    ((int)(__typeof__(cfg->name))(value) == (value)                                                \
         ? (cfg->name = (__typeof__(cfg->name))(value), true)                                      \
         : cfg_reject_range(#name, (value)))

#define CFG_NUMBER(name, default)                                                                  \
    {                                                                                              \
        if (root != NULL) {                                                                        \
            if (operation == CFG_SET || operation == CFG_MERGE) {                                  \
                CFG_JSON_ITEM(name)                                                                \
                int value;                                                                         \
                if (item != NULL &&                                                                \
                    !(cfg_json_int(item, #name, &value) && CFG_ASSIGN_INT(name, value)))           \
                    use_default = operation == CFG_SET;                                            \
                if (use_default) cfg->name = default;                                              \
            } else {                                                                               \
                cJSON_AddNumberToObject(root, #name, (int)cfg->name);                              \
            }                                                                                      \
        } else if (key != NULL && !strcasecmp(key, #name)) {                                       \
            if (operation == CFG_GET) {                                                            \
                if (out_val != NULL) snprintf(out_val, len, "%d", (int)cfg->name);                 \
            } else if (in_val != NULL) {                                                           \
                int value;                                                                         \
                if (cfg_parse_int(in_val, #name, &value)) (void)CFG_ASSIGN_INT(name, value);       \
            }                                                                                      \
            return true;                                                                           \
        } else {                                                                                   \
            if (operation == CFG_SET && key == NULL) {                                             \
                cfg->name = default;                                                               \
            }                                                                                      \
        }                                                                                          \
    }

// Enum fields are stored as int; the type argument is kept for readability at the call site.
#define CFG_ENUM(name, type, default) CFG_NUMBER(name, default)

#define CFG_BOOL(name, default)                                                                    \
    {                                                                                              \
        if (root != NULL) {                                                                        \
            if (operation == CFG_SET || operation == CFG_MERGE) {                                  \
                CFG_JSON_ITEM(name)                                                                \
                if (item != NULL && !cfg_json_bool(item, #name, &cfg->name))                       \
                    use_default = operation == CFG_SET;                                            \
                if (use_default) cfg->name = default;                                              \
            } else {                                                                               \
                cJSON_AddBoolToObject(root, #name, cfg->name);                                     \
            }                                                                                      \
        } else if (key != NULL && !strcasecmp(key, #name)) {                                       \
            if (operation == CFG_GET) {                                                            \
                if (out_val != NULL) strlcat(out_val, cfg->name ? "true" : "false", len);          \
            } else if (in_val != NULL) {                                                           \
                cfg->name = atob(in_val);                                                          \
            }                                                                                      \
            return true;                                                                           \
        } else {                                                                                   \
            if (operation == CFG_SET && key == NULL) {                                             \
                cfg->name = default;                                                               \
            }                                                                                      \
        }                                                                                          \
    }

bool atob(const char* a);
esp_err_t config_init(void);
void config_serialize(config_t* cfg, char* buf, size_t buflen);
esp_err_t config_deserialize(config_t* cfg, const char* buf);
esp_err_t config_load_from_sd(const char* filename, config_t* cfg);
esp_err_t config_save_to_sd(const char* filename, config_t* cfg);
void config_load_default(config_t* cfg);
void config_to_json(cJSON* root, config_t* cfg);
void json_to_config(cJSON* root, config_t* cfg);
void json_to_config_merge(cJSON* root, config_t* cfg);
migration_result_t config_system_migrate(cJSON* root);

#ifdef __cplusplus
}
#endif

#endif
