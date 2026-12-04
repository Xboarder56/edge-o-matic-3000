#include "util/config_schema.h"
#include "assets/config_help.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char lower(char c) {
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool equal_nocase(const char* a, const char* b) {
    while (*a != '\0' && lower(*a) == lower(*b)) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool has_suffix(const char* key, const char* suffix) {
    size_t key_len = strlen(key), suffix_len = strlen(suffix);
    return key_len > suffix_len && strcmp(key + key_len - suffix_len, suffix) == 0;
}

const char* config_schema_unit(const char* key) {
    if (has_suffix(key, "_ms")) return "ms";
    if (has_suffix(key, "_s") || has_suffix(key, "_seconds")) return "s";
    if (has_suffix(key, "_hz")) return "Hz";
    if (has_suffix(key, "_percent")) return "%";
    return NULL;
}

// One line per text in include/assets/config_help.h: the macro KEY_HELP belongs to the setting
// "key". test_config_schema.c reads that header and fails if a text is missing here.
#define HELP(KEY) { #KEY, KEY##_HELP }

static const struct {
    const char* key; // in capitals, as in the macro name
    const char* text;
} HELP_TEXTS[] = {
    HELP(WIFI_SSID),
    HELP(WIFI_KEY),
    HELP(WIFI_ON),
    HELP(BT_DISPLAY_NAME),
    HELP(BT_ON),
    HELP(FORCE_BT_COEX),
    HELP(LED_BRIGHTNESS),
    HELP(WEBSOCKET_PORT),
    HELP(USE_SSL),
    HELP(HOSTNAME),
    HELP(TIME_ZONE),
    HELP(REMOTE_CONSOLE_ENABLED),
    HELP(MOTOR_MAX_SPEED),
    HELP(MOTOR_MIN_SPEED),
    HELP(COOLDOWN_DELAY_MS),
    HELP(COOLDOWN_RANDOM_MS),
    HELP(AROUSAL_HOLDOFF_MS),
    HELP(MOTOR_RAMP_TIME_S),
    HELP(SCREEN_DIM_SECONDS),
    HELP(SCREEN_TIMEOUT_SECONDS),
    HELP(REVERSE_MENU_SCROLL),
    HELP(PRESSURE_SMOOTHING),
    HELP(CLASSIC_SERIAL),
    HELP(SENSITIVITY_THRESHOLD),
    HELP(UPDATE_FREQUENCY_HZ),
    HELP(SENSOR_SENSITIVITY),
    HELP(USE_AVERAGE_VALUES),
    HELP(RECORD_AUTO_SESSIONS),
    HELP(RECORD_KNOB_MARKS),
    HELP(VIBRATION_MODE),
    HELP(AROUSAL_DECAY_RATE),
    HELP(AROUSAL_DECAY_MODE),
    HELP(AROUSAL_PEAK_MIN_AMPLITUDE),
    HELP(AROUSAL_EARLY_STOP),
    HELP(AROUSAL_LIMIT_FLOOR_PERCENT),
    HELP(CALIBRATE_LIMIT_PERCENT),
    HELP(AROUSAL_DRIFT_FOLLOW_S),
    HELP(OD_MODE),
    HELP(OD_SUSTAINED_THRESHOLD),
    HELP(OD_SUSTAINED_FALLBACK_MS),
    HELP(OD_SUSTAINED_DROPOUT_MS),
    HELP(OD_PEAK_MIN_AMPLITUDE),
    HELP(OD_RHYTHMIC_MIN_PEAKS),
    HELP(OD_RHYTHMIC_INTERVAL_MIN_MS),
    HELP(OD_RHYTHMIC_INTERVAL_MAX_MS),
    HELP(OD_RHYTHMIC_INTERVAL_VARIANCE_MS),
    HELP(OD_RHYTHMIC_TIMEOUT_MS),
    HELP(OD_RELAX_GATE),
    HELP(OD_RELAX_GATE_COUNTS),
    HELP(OD_AROUSAL_GATE_PERCENT),
    HELP(OD_RECOVERY_MS),
    HELP(OD_AUTO_REZERO_MS),
    HELP(OD_AUTO_REZERO_BEFORE_ORGASM),
    HELP(OD_CLENCH_AROUSAL_BOOST),
    HELP(OD_CLENCH_AROUSAL_BOOST_AMOUNT),
    HELP(OD_DETECTION_ARMED),
};

#define HELP_COUNT (sizeof(HELP_TEXTS) / sizeof(HELP_TEXTS[0]))

size_t config_schema_help_count(void) {
    return HELP_COUNT;
}

const char* config_schema_help_key(size_t index) {
    return index < HELP_COUNT ? HELP_TEXTS[index].key : NULL;
}

const char* config_schema_help(const char* key) {
    for (size_t i = 0; i < HELP_COUNT; i++) {
        if (equal_nocase(key, HELP_TEXTS[i].key)) return HELP_TEXTS[i].text;
    }
    return NULL;
}

bool config_schema_is_secret(const char* key) {
    return equal_nocase(key, "wifi_key");
}

bool config_schema_is_local_only(const char* key) {
    return key != NULL && equal_nocase(key, "remote_console_enabled");
}

// Value names in value order from 0 (the enums in include/config.h). config_schema_get only uses
// a list that has exactly as many names as the range check allows values, so a list that falls
// behind the enum is left out of the schema instead of mislabelling a value.
static const struct {
    const char* key;
    const char* names;
} ENUM_NAMES[] = {
    { "od_mode", "auto,rhythmic,sustained" },
    { "vibration_mode", "global_sync,ramp_stop,depletion,enhancement,pattern" },
    { "denial_count_mode", "decimal,8bit,hex" },
};

const char* config_schema_enum_names(const char* key, int* count) {
    for (size_t i = 0; i < sizeof(ENUM_NAMES) / sizeof(ENUM_NAMES[0]); i++) {
        if (strcmp(key, ENUM_NAMES[i].key) != 0) continue;
        if (count != NULL) {
            *count = 1;
            for (const char* p = ENUM_NAMES[i].names; *p != '\0'; p++) {
                if (*p == ',') (*count)++;
            }
        }
        return ENUM_NAMES[i].names;
    }
    return NULL;
}

// A bounded text writer: once something does not fit, `failed` stays set.
typedef struct {
    char* buf;
    size_t size;
    size_t len;
    bool failed;
} writer_t;

static void put(writer_t* w, const char* fmt, ...) {
    if (w->failed) return;

    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(w->buf + w->len, w->size - w->len, fmt, args);
    va_end(args);

    if (n < 0 || (size_t)n >= w->size - w->len) {
        w->failed = true;
    } else {
        w->len += (size_t)n;
    }
}

static void put_char(writer_t* w, char c) {
    if (w->failed) return;
    if (w->size - w->len < 2) {
        w->failed = true;
        return;
    }
    w->buf[w->len++] = c;
    w->buf[w->len] = '\0';
}

// A JSON string with its quotes. `len` bytes of `text` are written.
static void put_string(writer_t* w, const char* text, size_t len) {
    put_char(w, '"');
    for (size_t i = 0; i < len && !w->failed; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') {
            put_char(w, '\\');
            put_char(w, (char)c);
        } else if (c == '\n') {
            put_char(w, '\\');
            put_char(w, 'n');
        } else if (c < 0x20) {
            put(w, "\\u%04x", c);
        } else {
            put_char(w, (char)c);
        }
    }
    put_char(w, '"');
}

static const char* type_name(config_schema_type_t type) {
    switch (type) {
    case CONFIG_SCHEMA_STRING: return "string";
    case CONFIG_SCHEMA_BOOL: return "bool";
    case CONFIG_SCHEMA_ENUM: return "enum";
    default: return "int";
    }
}

int config_schema_write_item(
    char* buf, size_t size, const config_schema_item_t* item, bool with_help
) {
    if (buf == NULL || size == 0) return -1;
    writer_t w = { .buf = buf, .size = size };

    put(&w, "{\"key\":");
    put_string(&w, item->key, strlen(item->key));
    put(&w, ",\"type\":\"%s\",\"default\":", type_name(item->type));

    switch (item->type) {
    case CONFIG_SCHEMA_STRING:
        if (item->default_str == NULL) {
            put(&w, "null");
        } else {
            put_string(&w, item->default_str, strlen(item->default_str));
        }
        if (item->max_len > 0) put(&w, ",\"maxLen\":%u", (unsigned)item->max_len);
        break;

    case CONFIG_SCHEMA_BOOL: put(&w, item->default_int ? "true" : "false"); break;

    default:
        put(&w, "%d", item->default_int);
        if (item->has_min) put(&w, ",\"min\":%d", item->min);
        if (item->has_max) put(&w, ",\"max\":%d", item->max);
        if (item->min_nonzero > 0) put(&w, ",\"minNonZero\":%d", item->min_nonzero);
        break;
    }

    if (item->type == CONFIG_SCHEMA_ENUM) {
        int count = 0;
        const char* names = config_schema_enum_names(item->key, &count);
        // Only when the names cover exactly the values the firmware accepts.
        if (names != NULL && item->has_min && item->has_max && item->min == 0 &&
            item->max == count - 1) {
            put(&w, ",\"values\":[");
            for (const char* name = names; name != NULL;) {
                const char* comma = strchr(name, ',');
                put_string(&w, name, comma ? (size_t)(comma - name) : strlen(name));
                if (comma) put(&w, ",");
                name = comma ? comma + 1 : NULL;
            }
            put(&w, "]");
        }
    }

    const char* unit = config_schema_unit(item->key);
    if (unit != NULL) {
        put(&w, ",\"unit\":");
        put_string(&w, unit, strlen(unit));
    }

    if (config_schema_is_secret(item->key)) put(&w, ",\"secret\":true");
    if (config_schema_is_local_only(item->key)) put(&w, ",\"localOnly\":true");
    if (item->restart) put(&w, ",\"restart\":true");

    const char* help = with_help ? config_schema_help(item->key) : NULL;
    if (help != NULL) {
        put(&w, ",\"help\":");
        put_string(&w, help, strlen(help));
    }

    put(&w, "}");
    return w.failed ? -1 : (int)w.len;
}

static uint32_t fnv1a(uint32_t hash, const void* data, size_t len) {
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < len; i++) {
        hash ^= p[i];
        hash *= 16777619u;
    }
    return hash;
}

uint32_t config_schema_fingerprint(const void* cfg, const config_schema_item_t* item) {
    const char* field = (const char*)cfg + item->offset;
    uint32_t hash = 2166136261u;
    if (item->type != CONFIG_SCHEMA_STRING) return fnv1a(hash, field, item->size);

    // A string kept on the heap (CFG_STRING_PTR) has no fixed length: the field is the pointer.
    // Compare the text, not the pointer: setting the same text again allocates a new copy.
    if (item->max_len == 0 && item->size == sizeof(char*)) {
        const char* text;
        memcpy(&text, field, sizeof(text));
        // NULL (no value, use the built-in default) differs from "" and from any path or URL.
        if (text == NULL) return fnv1a(hash, "\xff", 1);
        return fnv1a(hash, text, strlen(text));
    }
    return fnv1a(hash, field, strnlen(field, item->size));
}

void config_restart_pass_item(config_restart_pass_t* pass, const config_schema_item_t* item) {
    // Past the limit a setting is not compared; a native test keeps the list below it.
    if (!item->restart || pass->index >= CONFIG_RESTART_MAX) return;
    uint32_t now = config_schema_fingerprint(pass->cfg, item);
    if (pass->was == NULL) {
        pass->snap->fingerprint[pass->index++] = now;
    } else if (pass->was->fingerprint[pass->index++] != now) {
        pass->changed++;
        if (pass->on_change != NULL) pass->on_change(item->key, pass->arg);
    }
}
