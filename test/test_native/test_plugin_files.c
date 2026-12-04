/**
 * Names of a plugin's files (src/util/plugin_files.c): what pluginRemove renames, and when the boot
 * puts plugin.prev back.
 */
#include "../../src/util/plugin_files.c"

#include <string.h>
#include <unity.h>

void test_plugin_file_swap_ext(void) {
    char out[PLUGIN_FILE_PATH_MAX];
    TEST_ASSERT_TRUE(plugin_file_swap_ext(out, sizeof(out), "/sd/plugins/a/plugin.json", ".json", ".off"));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/a/plugin.off", out);
    TEST_ASSERT_TRUE(plugin_file_swap_ext(out, sizeof(out), "/sd/plugins/a.json", ".json", ".prev"));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/a.prev", out);
    TEST_ASSERT_TRUE(plugin_file_swap_ext(out, sizeof(out), "/sd/plugins/a/plugin.off", ".off", ".json"));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/a/plugin.json", out);

    // Not ending in the extension, or nothing before it: refused, out empty.
    static const char* const bad[] = { "/sd/plugins/a/plugin.jsonx", "/sd/plugins/a.JSON.bak",
                                       ".json", "", "/sd/plugins/a/plugin" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        strcpy(out, "x");
        TEST_ASSERT_FALSE_MESSAGE(plugin_file_swap_ext(out, sizeof(out), bad[i], ".json", ".off"), bad[i]);
        TEST_ASSERT_EQUAL_STRING("", out);
    }

    // The result must fit, terminator included.
    char small[11];
    TEST_ASSERT_TRUE(plugin_file_swap_ext(small, sizeof(small), "/p/a.json", ".json", ".prev")); // 9+1
    TEST_ASSERT_EQUAL_STRING("/p/a.prev", small);
    TEST_ASSERT_TRUE(plugin_file_swap_ext(small, sizeof(small), "/p/ab.json", ".json", ".prev")); // 10+1
    TEST_ASSERT_EQUAL_STRING("/p/ab.prev", small);
    TEST_ASSERT_FALSE(plugin_file_swap_ext(small, sizeof(small), "/p/abc.json", ".json", ".prev"));
}

void test_plugin_file_candidates(void) {
    char out[PLUGIN_FILE_CANDIDATES_MAX][PLUGIN_FILE_PATH_MAX];

    // Not loaded: the folder, then the flat file.
    TEST_ASSERT_EQUAL(2, plugin_file_candidates(out, "/sd", "smart-lock", NULL));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/smart-lock/plugin.json", out[0]);
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/smart-lock.json", out[1]);

    // Loaded from its folder: not repeated, even spelled another way (FAT ignores case).
    TEST_ASSERT_EQUAL(2, plugin_file_candidates(out, "/sd", "smart-lock", "/sd/plugins/smart-lock/plugin.json"));
    TEST_ASSERT_EQUAL(2, plugin_file_candidates(out, "/sd", "smart-lock", "/sd/plugins/Smart-Lock/plugin.json"));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/Smart-Lock/plugin.json", out[0]);
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/smart-lock.json", out[1]);

    // Loaded from a file or folder of another name: that one first, then both of its own name.
    TEST_ASSERT_EQUAL(3, plugin_file_candidates(out, "/sd", "smart-lock", "/sd/plugins/lock-v2.json"));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/lock-v2.json", out[0]);
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/smart-lock/plugin.json", out[1]);
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/smart-lock.json", out[2]);

    // A loaded path that cannot take ".off" or ".prev" is left out.
    TEST_ASSERT_EQUAL(2, plugin_file_candidates(out, "/sd", "a", "/sd/plugins/a/plugin.txt"));
    char longpath[PLUGIN_FILE_PATH_MAX + 8];
    memset(longpath, 'x', sizeof(longpath));
    strcpy(longpath + sizeof(longpath) - 6, ".json");
    TEST_ASSERT_EQUAL(2, plugin_file_candidates(out, "/sd", "a", longpath));
    TEST_ASSERT_EQUAL_STRING("/sd/plugins/a/plugin.json", out[0]);
}

void test_plugin_file_prev_never_brings_back_a_removed_plugin(void) {
    // An install cut short between its two renames: put the old file back.
    TEST_ASSERT_TRUE(plugin_file_restore_prev(false, true, false));
    // Removed (plugin.json renamed to plugin.off), plugin.prev still there: leave it.
    TEST_ASSERT_FALSE(plugin_file_restore_prev(false, true, true));
    // plugin.json is there: nothing to restore, whatever else is.
    TEST_ASSERT_FALSE(plugin_file_restore_prev(true, true, false));
    TEST_ASSERT_FALSE(plugin_file_restore_prev(true, true, true));
    TEST_ASSERT_FALSE(plugin_file_restore_prev(false, false, false));
    TEST_ASSERT_FALSE(plugin_file_restore_prev(false, false, true));
}

void test_plugin_file_remove_action(void) {
    TEST_ASSERT_EQUAL(PLUGIN_REMOVE_RENAME, plugin_file_remove_action(true, false));
    // Removed before, then installed again: the new file is turned off, the old .off makes way.
    TEST_ASSERT_EQUAL(PLUGIN_REMOVE_RENAME, plugin_file_remove_action(true, true));
    // Removed twice before a restart: nothing to do, not an error.
    TEST_ASSERT_EQUAL(PLUGIN_REMOVE_ALREADY, plugin_file_remove_action(false, true));
    TEST_ASSERT_EQUAL(PLUGIN_REMOVE_NONE, plugin_file_remove_action(false, false));
}

void test_plugin_guard_action(void) {
    const char* folder = "/sd/plugins/a/plugin.json";
    const char* flat = "/sd/plugins/a.json";

    // No entry: the last boot did not end while loading a plugin.
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_NONE, plugin_guard_action(NULL, "/sd", true, 1));

    // A crash (panic or watchdog) while loading: turned off at once, whatever the count.
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_DISABLE, plugin_guard_action(folder, "/sd", true, 1));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_DISABLE, plugin_guard_action(flat, "/sd", true, 1));

    // A power-off while loading: loaded again once, turned off the second time in a row.
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_RETRY, plugin_guard_action(folder, "/sd", false, 1));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_DISABLE, plugin_guard_action(folder, "/sd", false, 2));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_DISABLE, plugin_guard_action(folder, "/sd", false, 200));

    // Anything but a plugin file under <mount>/plugins is never renamed, crash or not.
    static const char* const bad[] = {
        "", "/sd/config.json", "/sd/plugins/.json", "/sd/plugins/a/plugin.off",
        "/sd/plugins/../config.json", "/sd/plugins/a/../../config.json", "/other/plugins/a.json",
        "/sdx/plugins/a.json", "/sd/pluginsx/a.json", "plugins/a.json", "/sd/plugins/a.JSON",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_EQUAL_MESSAGE(PLUGIN_GUARD_NONE, plugin_guard_action(bad[i], "/sd", true, 1), bad[i]);
    }
    char longpath[PLUGIN_FILE_PATH_MAX + 1];
    memset(longpath, 'x', sizeof(longpath));
    memcpy(longpath, "/sd/plugins/", 12);
    strcpy(longpath + sizeof(longpath) - 6, ".json");
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_NONE, plugin_guard_action(longpath, "/sd", true, 1));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_NONE, plugin_guard_action(folder, NULL, true, 1));
}

void test_plugin_guard_next_count(void) {
    const char* a = "/sd/plugins/a/plugin.json";
    const char* b = "/sd/plugins/b/plugin.json";
    // The first boot to start loading a file, or the last boot ended in another file.
    TEST_ASSERT_EQUAL(1, plugin_guard_next_count(a, NULL, 0));
    TEST_ASSERT_EQUAL(1, plugin_guard_next_count(a, b, 1));
    // The same file again: one more, never past the limit (no wrap in the stored byte).
    TEST_ASSERT_EQUAL(2, plugin_guard_next_count(a, a, 1));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_POWER_OFFS, plugin_guard_next_count(a, a, PLUGIN_GUARD_POWER_OFFS));
    TEST_ASSERT_EQUAL(PLUGIN_GUARD_POWER_OFFS, plugin_guard_next_count(a, a, 255));
}
