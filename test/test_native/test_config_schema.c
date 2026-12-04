/**
 * The setting schema (WebSocket configSchema): that the list of settings in src/config.c
 * describes itself correctly, that every help text of include/assets/config_help.h reaches the
 * schema, and how one setting is written as JSON (src/util/config_schema.c).
 *
 * The ranges are not covered here: they come from the range check in src/config_defs.c, which
 * needs the device's libraries. tools/ws-stress/ws_contract.py --schema checks them on a device.
 */

// On the device src/config.c gets these through the framework's headers.
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// src/config.c copies strings with strlcpy/strlcat, which not every C library has.
static size_t test_strlcpy(char* dst, const char* src, size_t size) {
    size_t len = strlen(src);
    if (size > 0) {
        size_t n = len < size - 1 ? len : size - 1;
        memcpy(dst, src, n);
        dst[n] = '\0';
    }
    return len;
}
static size_t test_strlcat(char* dst, const char* src, size_t size) {
    size_t used = strlen(dst);
    return used < size ? used + test_strlcpy(dst + used, src, size - used) : used + strlen(src);
}
#undef strlcpy
#undef strlcat
#define strlcpy test_strlcpy
#define strlcat test_strlcat

#include "../../src/config.c"
#include "../../src/util/config_schema.c"

#include <unity.h>

// What the CFG_* macros call for the operations these tests never run (get, set, merge).
static void not_reached(void) {
    TEST_FAIL_MESSAGE("a config get/set path ran in a schema test");
}
cJSON* cJSON_GetObjectItem(const cJSON* o, const char* s) { not_reached(); return NULL; }
cJSON* cJSON_AddStringToObject(cJSON* o, const char* n, const char* s) { not_reached(); return NULL; }
cJSON* cJSON_AddNumberToObject(cJSON* o, const char* n, double d) { not_reached(); return NULL; }
cJSON* cJSON_AddBoolToObject(cJSON* o, const char* n, int b) { not_reached(); return NULL; }
bool cfg_json_string(const cJSON* i, const char* n, char* d, size_t s) { not_reached(); return false; }
bool cfg_json_string_ptr(const cJSON* i, const char* n, char** d, const char* p) { not_reached(); return false; }
bool cfg_json_int(const cJSON* i, const char* n, int* o) { not_reached(); return false; }
bool cfg_json_bool(const cJSON* i, const char* n, bool* o) { not_reached(); return false; }
bool cfg_set_string(const char* i, const char* n, char* d, size_t s) { not_reached(); return false; }
bool cfg_set_string_ptr(const char* i, const char* n, char** d, const char* p) { not_reached(); return false; }
bool cfg_parse_int(const char* i, const char* n, int* o) { not_reached(); return false; }
void cfg_reset_string_ptr(char** d, const char* p) { not_reached(); }
bool cfg_reject_range(const char* n, int v) { not_reached(); return false; }
bool atob(const char* a) { not_reached(); return false; }

// The visitor that config_defs.c supplies on the device: here it collects every setting.
#define MAX_ITEMS 200
static config_schema_item_t items[MAX_ITEMS];
static size_t item_count;

void cfg_schema_visit(void* visitor, const config_schema_item_t* item) {
    TEST_ASSERT_EQUAL_PTR(items, visitor);
    TEST_ASSERT_TRUE(item_count < MAX_ITEMS);
    items[item_count++] = *item;
}

static void collect(void) {
    item_count = 0;
    // No config is passed: describing the settings must not read or write one.
    TEST_ASSERT_FALSE(_config_defs(CFG_SCHEMA, NULL, NULL, NULL, NULL, (char*)items, 0, NULL));
}

static const config_schema_item_t* find(const char* key) {
    for (size_t i = 0; i < item_count; i++) {
        if (!strcmp(items[i].key, key)) return &items[i];
    }
    TEST_FAIL_MESSAGE(key);
    return NULL;
}

void test_schema_lists_every_setting_once(void) {
    collect();
    // 60 settings when this test was written; the list only grows.
    TEST_ASSERT_GREATER_OR_EQUAL(60, item_count);
    for (size_t i = 0; i < item_count; i++) {
        TEST_ASSERT_NOT_NULL(items[i].key);
        TEST_ASSERT_TRUE(items[i].key[0] != '\0');
        for (size_t j = 0; j < i; j++) {
            TEST_ASSERT_TRUE_MESSAGE(strcmp(items[i].key, items[j].key) != 0, items[i].key);
        }
    }
    // In the order of the list in config.c, which is the order of configList.
    TEST_ASSERT_EQUAL_STRING("wifi_ssid", items[0].key);
    TEST_ASSERT_EQUAL_STRING("wifi_key", items[1].key);
}

void test_schema_types_and_defaults_come_from_the_list(void) {
    collect();

    const config_schema_item_t* item = find("bt_display_name");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_STRING, item->type);
    TEST_ASSERT_EQUAL_STRING("Edge-o-Matic 3000", item->default_str);
    TEST_ASSERT_EQUAL_size_t(sizeof(Config.bt_display_name) - 1, item->max_len);

    item = find("wifi_key");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_STRING, item->type);
    TEST_ASSERT_EQUAL_STRING("", item->default_str);
    TEST_ASSERT_EQUAL_size_t(WIFI_KEY_MAX_LEN, item->max_len);

    // A string kept on the heap has no fixed length, and may have no default.
    item = find("ssl_cacert_path");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_STRING, item->type);
    TEST_ASSERT_NULL(item->default_str);
    TEST_ASSERT_EQUAL_size_t(0, item->max_len);
    TEST_ASSERT_EQUAL_STRING(REMOTE_UPDATE_URL, find("remote_update_url")->default_str);

    item = find("wifi_on");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_BOOL, item->type);
    TEST_ASSERT_EQUAL(0, item->default_int);
    TEST_ASSERT_EQUAL(1, find("mdns_enabled")->default_int);

    item = find("sensitivity_threshold");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_INT, item->type);
    TEST_ASSERT_EQUAL(600, item->default_int);

    item = find("vibration_mode");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_ENUM, item->type);
    TEST_ASSERT_EQUAL(RampStop, item->default_int);
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_ENUM, find("od_mode")->type);
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_ENUM, find("denial_count_mode")->type);
}

void test_schema_storage_matches_the_config_struct(void) {
    collect();

    // A one-byte setting can hold 0 to 255, an int anything: the range check narrows these.
    const config_schema_item_t* item = find("motor_max_speed");
    TEST_ASSERT_EQUAL_size_t(offsetof(config_t, motor_max_speed), item->offset);
    TEST_ASSERT_EQUAL_size_t(1, item->size);
    TEST_ASSERT_EQUAL(0, item->min);
    TEST_ASSERT_EQUAL(255, item->max);

    item = find("cooldown_delay_ms");
    TEST_ASSERT_EQUAL_size_t(offsetof(config_t, cooldown_delay_ms), item->offset);
    TEST_ASSERT_EQUAL_size_t(sizeof(int), item->size);
    TEST_ASSERT_EQUAL(INT_MIN, item->min);
    TEST_ASSERT_EQUAL(INT_MAX, item->max);

    // Every number is stored in one of the two sizes config_schema_get() can ask about.
    for (size_t i = 0; i < item_count; i++) {
        if (items[i].type != CONFIG_SCHEMA_INT && items[i].type != CONFIG_SCHEMA_ENUM) continue;
        TEST_ASSERT_TRUE_MESSAGE(
            items[i].size == 1 || items[i].size == sizeof(int), items[i].key
        );
    }
}

void test_schema_units_come_from_the_key(void) {
    TEST_ASSERT_EQUAL_STRING("ms", config_schema_unit("cooldown_delay_ms"));
    TEST_ASSERT_EQUAL_STRING("s", config_schema_unit("motor_ramp_time_s"));
    TEST_ASSERT_EQUAL_STRING("s", config_schema_unit("screen_dim_seconds"));
    TEST_ASSERT_EQUAL_STRING("Hz", config_schema_unit("update_frequency_hz"));
    TEST_ASSERT_EQUAL_STRING("%", config_schema_unit("od_arousal_gate_percent"));
    TEST_ASSERT_NULL(config_schema_unit("motor_max_speed"));
    TEST_ASSERT_NULL(config_schema_unit("od_rhythmic_min_peaks"));
    TEST_ASSERT_NULL(config_schema_unit("use_ssl"));
    TEST_ASSERT_NULL(config_schema_unit("_ms"));
}

void test_schema_only_the_wifi_password_is_secret(void) {
    collect();
    for (size_t i = 0; i < item_count; i++) {
        TEST_ASSERT_EQUAL_MESSAGE(
            strcmp(items[i].key, "wifi_key") == 0, config_schema_is_secret(items[i].key),
            items[i].key
        );
    }
    TEST_ASSERT_TRUE(config_schema_is_secret("WIFI_KEY"));
}

void test_schema_every_help_text_belongs_to_a_setting(void) {
    collect();
    TEST_ASSERT_GREATER_OR_EQUAL(51, config_schema_help_count());
    for (size_t h = 0; h < config_schema_help_count(); h++) {
        const char* key = config_schema_help_key(h);
        bool found = false;
        for (size_t i = 0; i < item_count && !found; i++) {
            found = equal_nocase(items[i].key, key);
        }
        TEST_ASSERT_TRUE_MESSAGE(found, key);
        TEST_ASSERT_NOT_NULL(config_schema_help(key));
    }
    TEST_ASSERT_EQUAL_STRING(MOTOR_MAX_SPEED_HELP, config_schema_help("motor_max_speed"));
    TEST_ASSERT_NULL(config_schema_help("no_such_setting"));
}

// The directory this test file is in, from the path it was compiled with.
static FILE* open_help_header(void) {
    static const char tail[] = "include/assets/config_help.h";
    char path[1024];
    const char* file = __FILE__;
    const char* cut = strstr(file, "test/test_native/");
    size_t root = cut ? (size_t)(cut - file) : 0;
    TEST_ASSERT_TRUE(root + sizeof(tail) < sizeof(path));
    memcpy(path, file, root);
    strcpy(path + root, tail);
    return fopen(path, "r");
}

void test_schema_no_help_text_is_left_out(void) {
    // config_help.h is a list of macros that C cannot enumerate, so read the file itself: every
    // "#define KEY_HELP" in it must be in the table of config_schema.c.
    FILE* header = open_help_header();
    TEST_ASSERT_NOT_NULL_MESSAGE(header, "cannot open include/assets/config_help.h");

    char line[1024];
    size_t seen = 0;
    while (fgets(line, sizeof(line), header)) {
        // "#define KEY_HELP _HELPSTR(...": the key is what stands between the two fixed parts.
        static const char head[] = "#define ";
        char* tail = strstr(line, "_HELP _HELPSTR(");
        if (tail == NULL || strncmp(line, head, sizeof(head) - 1) != 0) continue;
        *tail = '\0';
        const char* name = line + sizeof(head) - 1;
        TEST_ASSERT_NOT_NULL_MESSAGE(config_schema_help(name), name);
        seen++;
    }
    fclose(header);
    TEST_ASSERT_EQUAL_size_t(config_schema_help_count(), seen);
}

static char json[1024];

static const char* written(const config_schema_item_t* item, bool with_help) {
    int len = config_schema_write_item(json, sizeof(json), item, with_help);
    TEST_ASSERT_GREATER_THAN(0, len);
    TEST_ASSERT_EQUAL_size_t(strlen(json), (size_t)len);
    return json;
}

void test_schema_json_for_each_type(void) {
    config_schema_item_t number = {
        .key = "od_recovery_ms", .type = CONFIG_SCHEMA_INT, .default_int = 3000,
        .has_min = true, .min = 0,
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"od_recovery_ms\",\"type\":\"int\",\"default\":3000,\"min\":0,\"unit\":\"ms\"}",
        written(&number, false)
    );

    config_schema_item_t zero_or = {
        .key = "arousal_drift_follow_s", .type = CONFIG_SCHEMA_INT, .default_int = 0,
        .has_min = true, .min = 0, .has_max = true, .max = 3600, .min_nonzero = 5,
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"arousal_drift_follow_s\",\"type\":\"int\",\"default\":0,\"min\":0,\"max\":3600,"
        "\"minNonZero\":5,\"unit\":\"s\"}",
        written(&zero_or, false)
    );

    config_schema_item_t flag = { .key = "use_ssl", .type = CONFIG_SCHEMA_BOOL, .default_int = 0 };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"use_ssl\",\"type\":\"bool\",\"default\":false}", written(&flag, false)
    );

    config_schema_item_t text = {
        .key = "hostname", .type = CONFIG_SCHEMA_STRING, .default_str = "eom3k", .max_len = 63,
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"hostname\",\"type\":\"string\",\"default\":\"eom3k\",\"maxLen\":63}",
        written(&text, false)
    );

    config_schema_item_t no_default = { .key = "ssl_cacert_path", .type = CONFIG_SCHEMA_STRING };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"ssl_cacert_path\",\"type\":\"string\",\"default\":null}",
        written(&no_default, false)
    );
}

void test_schema_only_the_remote_console_switch_is_local_only(void) {
    collect();
    size_t found = 0;
    for (size_t i = 0; i < item_count; i++) {
        bool is_switch = strcmp(items[i].key, "remote_console_enabled") == 0;
        TEST_ASSERT_EQUAL_MESSAGE(
            is_switch, config_schema_is_local_only(items[i].key), items[i].key
        );
        if (is_switch) found++;
    }
    TEST_ASSERT_EQUAL_size_t(1, found);

    // Keys are read in any letter case, so the check must be too.
    TEST_ASSERT_TRUE(config_schema_is_local_only("REMOTE_CONSOLE_ENABLED"));
    TEST_ASSERT_TRUE(config_schema_is_local_only("Remote_Console_Enabled"));
    TEST_ASSERT_FALSE(config_schema_is_local_only("remote_console_enabled "));
    TEST_ASSERT_FALSE(config_schema_is_local_only("remote_console"));
    TEST_ASSERT_FALSE(config_schema_is_local_only(""));
    TEST_ASSERT_FALSE(config_schema_is_local_only(NULL));
}

void test_schema_remote_console_is_off_unless_set(void) {
    collect();
    const config_schema_item_t* item = find("remote_console_enabled");
    TEST_ASSERT_EQUAL(CONFIG_SCHEMA_BOOL, item->type);
    // The value a config.json without the key gets.
    TEST_ASSERT_EQUAL(0, item->default_int);
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"remote_console_enabled\",\"type\":\"bool\",\"default\":false,"
        "\"localOnly\":true}",
        written(item, false)
    );
    TEST_ASSERT_NOT_NULL(config_schema_help("remote_console_enabled"));
}

void test_schema_json_never_shows_a_value_for_the_password(void) {
    config_schema_item_t key = {
        .key = "wifi_key", .type = CONFIG_SCHEMA_STRING, .default_str = "", .max_len = 64,
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"wifi_key\",\"type\":\"string\",\"default\":\"\",\"maxLen\":64,\"secret\":true}",
        written(&key, false)
    );
}

void test_schema_json_names_enum_values_only_when_they_fit_the_range(void) {
    config_schema_item_t mode = {
        .key = "od_mode", .type = CONFIG_SCHEMA_ENUM, .default_int = 0,
        .has_min = true, .min = 0, .has_max = true, .max = 2,
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"od_mode\",\"type\":\"enum\",\"default\":0,\"min\":0,\"max\":2,"
        "\"values\":[\"auto\",\"rhythmic\",\"sustained\"]}",
        written(&mode, false)
    );

    // The firmware gained a fourth mode but the names did not: no names rather than wrong ones.
    mode.max = 3;
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"od_mode\",\"type\":\"enum\",\"default\":0,\"min\":0,\"max\":3}",
        written(&mode, false)
    );

    int count = 0;
    TEST_ASSERT_NOT_NULL(config_schema_enum_names("vibration_mode", &count));
    TEST_ASSERT_EQUAL(Pattern + 1, count);
    TEST_ASSERT_NOT_NULL(config_schema_enum_names("denial_count_mode", &count));
    TEST_ASSERT_EQUAL(DENIAL_COUNT_HEX + 1, count);
    TEST_ASSERT_NOT_NULL(config_schema_enum_names("od_mode", &count));
    TEST_ASSERT_EQUAL(OD_MODE_SUSTAINED + 1, count);
}

void test_schema_json_help_is_included_and_escaped(void) {
    config_schema_item_t item = {
        .key = "motor_max_speed", .type = CONFIG_SCHEMA_INT, .default_int = 128,
        .has_min = true, .min = 0, .has_max = true, .max = 255,
    };
    char expected[512];
    snprintf(
        expected, sizeof(expected),
        "{\"key\":\"motor_max_speed\",\"type\":\"int\",\"default\":128,\"min\":0,\"max\":255,"
        "\"help\":\"%s\"}",
        MOTOR_MAX_SPEED_HELP
    );
    TEST_ASSERT_EQUAL_STRING(expected, written(&item, true));

    // Quotes, backslashes and control characters in a default must stay valid JSON.
    config_schema_item_t odd = {
        .key = "x", .type = CONFIG_SCHEMA_STRING, .default_str = "a\"b\\c\nd\te",
    };
    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"x\",\"type\":\"string\",\"default\":\"a\\\"b\\\\c\\nd\\u0009e\"}",
        written(&odd, false)
    );
}

void test_schema_json_reports_a_buffer_that_is_too_small(void) {
    config_schema_item_t item = {
        .key = "od_auto_rezero_ms", .type = CONFIG_SCHEMA_INT, .default_int = 0,
        .has_min = true, .min = 0, .min_nonzero = 30000,
    };
    int full = config_schema_write_item(json, sizeof(json), &item, true);
    TEST_ASSERT_GREATER_THAN(0, full);

    // Exactly enough room (the text and its NUL) works; anything less is refused, and nothing is
    // written past the size given.
    char* exact = malloc((size_t)full + 1);
    TEST_ASSERT_EQUAL(full, config_schema_write_item(exact, (size_t)full + 1, &item, true));
    free(exact);

    for (size_t size = 0; size <= (size_t)full; size++) {
        char* small = malloc(size + 1);
        small[size] = 0x55;
        TEST_ASSERT_EQUAL(-1, config_schema_write_item(small, size, &item, true));
        TEST_ASSERT_EQUAL_HEX8(0x55, small[size]);
        free(small);
    }
}

void test_schema_every_setting_fits_one_page_with_its_help(void) {
    // The page size of configSchema (src/api/config.c): a description larger than a page could
    // never be sent.
    enum { PAGE = 3072 };
    static char page[PAGE];
    collect();
    size_t total = 0, largest = 0;
    for (size_t i = 0; i < item_count; i++) {
        config_schema_item_t item = items[i];
        // The widest numbers a description can carry.
        if (item.type == CONFIG_SCHEMA_INT || item.type == CONFIG_SCHEMA_ENUM) {
            item.has_min = item.has_max = true;
            item.min = INT_MIN;
            item.max = INT_MAX;
            item.min_nonzero = INT_MAX;
        }
        int len = config_schema_write_item(page, PAGE - 3, &item, true);
        TEST_ASSERT_GREATER_THAN_MESSAGE(0, len, item.key);
        total += (size_t)len;
        if ((size_t)len > largest) largest = (size_t)len;
    }
    TEST_ASSERT_LESS_THAN(PAGE / 2, largest);
    // The whole schema must stay a handful of pages.
    TEST_ASSERT_LESS_THAN(8 * PAGE, total);
}

// Settings that need a restart (CFG_RESTART in config.c). Each was checked against the code that
// reads it: at start-up or when Wi-Fi connects, never again while running (doc/Configuration.md).
static const char* const RESTART_KEYS[] = {
    "wifi_ssid", "wifi_key", "wifi_on", "bt_display_name", "bt_on", "websocket_port", "use_ssl",
    "ssl_cacert_path", "ssl_prvtkey_path", "hostname", "mdns_enabled",
    "language_file_name",
};
#define RESTART_KEY_COUNT (sizeof(RESTART_KEYS) / sizeof(RESTART_KEYS[0]))

static bool is_restart_key(const char* key) {
    for (size_t i = 0; i < RESTART_KEY_COUNT; i++) {
        if (!strcmp(RESTART_KEYS[i], key)) return true;
    }
    return false;
}

void test_schema_restart_flag_only_on_settings_read_at_start_up(void) {
    collect();
    size_t flagged = 0;
    for (size_t i = 0; i < item_count; i++) {
        TEST_ASSERT_EQUAL_MESSAGE(is_restart_key(items[i].key), items[i].restart, items[i].key);
        if (items[i].restart) flagged++;
    }
    // Every listed key exists, so a renamed setting cannot lose its flag unnoticed.
    TEST_ASSERT_EQUAL_size_t(RESTART_KEY_COUNT, flagged);
    // A snapshot holds this many; past it a setting would not be compared.
    TEST_ASSERT_LESS_OR_EQUAL_size_t(CONFIG_RESTART_MAX, flagged);

    // Live settings, read at each use or applied by the range check.
    TEST_ASSERT_FALSE(find("time_zone")->restart);
    TEST_ASSERT_FALSE(find("pressure_smoothing")->restart);
    TEST_ASSERT_FALSE(find("remote_update_url")->restart);
    TEST_ASSERT_FALSE(find("force_bt_coex")->restart);
    TEST_ASSERT_FALSE(find("motor_max_speed")->restart);
    TEST_ASSERT_FALSE(find("led_brightness")->restart); // applied by config_defs.c

    TEST_ASSERT_EQUAL_STRING(
        "{\"key\":\"mdns_enabled\",\"type\":\"bool\",\"default\":true,\"restart\":true}",
        written(find("mdns_enabled"), false)
    );
}

static char changed_keys[256];

static void note_change(const char* key, void* arg) {
    TEST_ASSERT_EQUAL_PTR(changed_keys, arg);
    if (changed_keys[0] != '\0') test_strlcat(changed_keys, ",", sizeof(changed_keys));
    test_strlcat(changed_keys, key, sizeof(changed_keys));
}

static void restart_pass(
    config_t* cfg, config_restart_snapshot_t* snap, const config_restart_snapshot_t* was,
    size_t* changed
) {
    config_restart_pass_t pass = {
        .cfg = cfg, .snap = snap, .was = was, .on_change = note_change, .arg = changed_keys,
    };
    for (size_t i = 0; i < item_count; i++) config_restart_pass_item(&pass, &items[i]);
    TEST_ASSERT_EQUAL_size_t(RESTART_KEY_COUNT, pass.index);
    if (changed != NULL) *changed = pass.changed;
}

// What json_to_config_merge() and set_config_value() do around a change: snapshot, change,
// compare. The merge itself needs the device's libraries; this runs the comparison on real
// config_t fields as the merge leaves them.
static size_t restart_changes(config_t* cfg, void (*change)(config_t*)) {
    config_restart_snapshot_t before;
    changed_keys[0] = '\0';
    restart_pass(cfg, &before, NULL, NULL);
    TEST_ASSERT_EQUAL_STRING("", changed_keys); // a snapshot reports nothing
    change(cfg);
    size_t changed = 0;
    restart_pass(cfg, NULL, &before, &changed);
    return changed;
}

static config_t cfg;
static char path_a[] = "/sd/ca.pem";
static char path_b[] = "/sd/ca.pem"; // the same text at another address

static void set_up_cfg(void) {
    memset(&cfg, 0, sizeof(cfg));
    test_strlcpy(cfg.wifi_ssid, "home", sizeof(cfg.wifi_ssid));
    test_strlcpy(cfg.hostname, "eom3k", sizeof(cfg.hostname));
    cfg.websocket_port = 80;
    cfg.motor_max_speed = 128;
    cfg.ssl_cacert_path = path_a;
}

static void change_mixed(config_t* c) {
    test_strlcpy(c->wifi_ssid, "other", sizeof(c->wifi_ssid)); // restart
    c->motor_max_speed = 200;                                    // live
    test_strlcpy(c->hostname, "eom3k", sizeof(c->hostname));     // same value again
    test_strlcpy(c->wifi_key, "secret12", sizeof(c->wifi_key));  // restart
}
static void change_same(config_t* c) {
    test_strlcpy(c->wifi_ssid, "home", sizeof(c->wifi_ssid));
    c->websocket_port = 80;
    c->ssl_cacert_path = path_b; // configSet copies a string anew even when it is the same
}
static void change_live_only(config_t* c) {
    c->motor_max_speed = 255;
    c->led_brightness = 10;
    test_strlcpy(c->time_zone, "CET-1", sizeof(c->time_zone));
}
static void change_path_to_null(config_t* c) {
    c->ssl_cacert_path = NULL;
}
static void change_port(config_t* c) {
    c->websocket_port = 8080;
}

void test_restart_changes_list_only_changed_restart_settings(void) {
    collect();
    set_up_cfg();
    // A configSet that mixes restart and live settings lists the restart ones that changed.
    TEST_ASSERT_EQUAL_size_t(2, restart_changes(&cfg, change_mixed));
    TEST_ASSERT_EQUAL_STRING("wifi_ssid,wifi_key", changed_keys);

    // The same values again (also a string at a new address) need no restart.
    set_up_cfg();
    TEST_ASSERT_EQUAL_size_t(0, restart_changes(&cfg, change_same));
    TEST_ASSERT_EQUAL_STRING("", changed_keys);

    // Only live settings: nothing.
    set_up_cfg();
    TEST_ASSERT_EQUAL_size_t(0, restart_changes(&cfg, change_live_only));

    // A path set back to none (NULL) is a change; so is a number.
    set_up_cfg();
    TEST_ASSERT_EQUAL_size_t(1, restart_changes(&cfg, change_path_to_null));
    TEST_ASSERT_EQUAL_STRING("ssl_cacert_path", changed_keys);
    set_up_cfg();
    TEST_ASSERT_EQUAL_size_t(1, restart_changes(&cfg, change_port));
    TEST_ASSERT_EQUAL_STRING("websocket_port", changed_keys);
}

void test_restart_fingerprint_reads_the_value_not_the_storage(void) {
    collect();
    set_up_cfg();
    const config_schema_item_t* ssid = find("wifi_ssid");
    uint32_t home = config_schema_fingerprint(&cfg, ssid);
    // Bytes after the end of the text do not count.
    cfg.wifi_ssid[6] = 'z'; // "home" ends at [4]
    TEST_ASSERT_EQUAL_UINT32(home, config_schema_fingerprint(&cfg, ssid));

    const config_schema_item_t* path = find("ssl_cacert_path");
    uint32_t a = config_schema_fingerprint(&cfg, path);
    cfg.ssl_cacert_path = path_b;
    TEST_ASSERT_EQUAL_UINT32(a, config_schema_fingerprint(&cfg, path));
    cfg.ssl_cacert_path = NULL;
    uint32_t none = config_schema_fingerprint(&cfg, path);
    cfg.ssl_cacert_path = "";
    TEST_ASSERT_NOT_EQUAL(none, config_schema_fingerprint(&cfg, path));
    TEST_ASSERT_NOT_EQUAL(a, none);
}
