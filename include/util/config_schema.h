#ifndef __util__config_schema_h
#define __util__config_schema_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * The description of one setting, as the WebSocket command configSchema reports it, and how that
 * description is written as JSON.
 *
 * Where each part comes from, so that the schema cannot drift from the firmware:
 *  - key, type, default, string length and storage range: the CFG_* list in src/config.c
 *    (config_schema_get in config_defs.c walks it);
 *  - min, max and "0 means off": the range check every config change goes through
 *    (_validate_ranges in config_defs.c), asked what it would do with out-of-range values;
 *  - unit: the key's own suffix (_ms, _s, _seconds, _hz, _percent);
 *  - help: include/assets/config_help.h, the text the device menus show;
 *  - names of enum values: a short table in config_schema.c, used only when it has exactly as
 *    many names as the range check allows values.
 *
 * This file has no dependencies beyond config_help.h, so the native tests build it as it is.
 */

typedef enum {
    CONFIG_SCHEMA_STRING,
    CONFIG_SCHEMA_INT,
    CONFIG_SCHEMA_BOOL,
    CONFIG_SCHEMA_ENUM, // stored and set as a number
} config_schema_type_t;

typedef struct {
    const char* key;
    config_schema_type_t type;
    const char* default_str; // strings: NULL is written as null
    int default_int;         // numbers and enums; booleans as 0 or 1
    bool has_min, has_max;   // numbers and enums
    int min, max;
    int min_nonzero; // above 0: the value is either 0 or at least this
    size_t max_len;  // strings: longest value in bytes; 0 if there is no fixed limit
    bool restart;    // a new value takes effect only after a restart (CFG_RESTART in config.c)
    // Where the value lives in config_t (not part of the JSON).
    size_t offset, size;
} config_schema_item_t;

/** "ms", "s", "Hz" or "%" from the key's suffix, or NULL. */
const char* config_schema_unit(const char* key);

/** The help text for a key (any letter case), or NULL if it has none. */
const char* config_schema_help(const char* key);

/** Number of keys that have a help text, and the key (in capitals) of entry `index`. */
size_t config_schema_help_count(void);
const char* config_schema_help_key(size_t index);

/**
 * A 32-bit fingerprint (FNV-1a) of the value of `item` in the config `cfg` points to: the text of
 * a string (a NULL string pointer has its own value), the bytes of anything else. Two values with
 * the same fingerprint are taken as equal; a different value matches by chance once in 2^32.
 */
uint32_t config_schema_fingerprint(const void* cfg, const config_schema_item_t* item);

// Most settings marked CFG_RESTART that a snapshot keeps (a native test checks the list stays
// below it). See config_restart_snapshot() in config_defs.h.
#define CONFIG_RESTART_MAX 16
typedef struct {
    uint32_t fingerprint[CONFIG_RESTART_MAX];
} config_restart_snapshot_t;

// One walk over the settings that takes a snapshot (was == NULL) or compares with one.
typedef struct {
    const void* cfg;                      // config_t
    config_restart_snapshot_t* snap;      // filled while taking a snapshot
    const config_restart_snapshot_t* was; // compared with otherwise
    size_t index;                         // restart settings seen so far
    size_t changed;                       // of them, how many differ from `was`
    void (*on_change)(const char* key, void* arg); // may be NULL
    void* arg;
} config_restart_pass_t;

/** Called for every setting, in list order: notes or compares the ones that need a restart. */
void config_restart_pass_item(config_restart_pass_t* pass, const config_schema_item_t* item);

/** True for settings whose value must not be shown or logged (the Wi-Fi password). */
bool config_schema_is_secret(const char* key);

/**
 * True for settings that can be changed only at the device (its menu, the USB console or
 * config.json on the card) and never by a WebSocket client or a plugin: the ones that decide what
 * the network may do. Any letter case, as the settings code reads keys. configSet and the plugin
 * function set_system_config ask this before they change anything.
 */
bool config_schema_is_local_only(const char* key);

/**
 * Names of an enum setting's values, as one comma-separated string in value order starting at 0,
 * or NULL. `count` receives the number of names.
 */
const char* config_schema_enum_names(const char* key, int* count);

/**
 * Write one setting as a JSON object.
 *
 * @return the number of characters written (the text is NUL terminated), or -1 if it does not fit
 *         in `size`; the buffer content is then unspecified.
 */
int config_schema_write_item(
    char* buf, size_t size, const config_schema_item_t* item, bool with_help
);

#ifdef __cplusplus
}
#endif

#endif
