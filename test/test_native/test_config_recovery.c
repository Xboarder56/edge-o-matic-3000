/**
 * What the device loads at start-up when config.json cannot be used (src/util/config_recovery.c).
 */
#include "../../src/util/config_recovery.c"

#include <string.h>
#include <unity.h>

void test_config_recovery_loads_the_backup_when_the_file_is_unusable(void) {
    config_recovery_t plan;

    // The file loaded: nothing else is done, with or without a backup.
    plan = config_recovery_plan(CONFIG_LOAD_OK, true);
    TEST_ASSERT_FALSE(plan.load_bak);
    TEST_ASSERT_FALSE(plan.set_aside);
    plan = config_recovery_plan(CONFIG_LOAD_OK, false);
    TEST_ASSERT_FALSE(plan.load_bak);

    // A restart or power cut between the save's rename and its write: only the backup is left.
    plan = config_recovery_plan(CONFIG_LOAD_MISSING, true);
    TEST_ASSERT_TRUE(plan.load_bak);
    TEST_ASSERT_FALSE(plan.set_aside);

    // One during the write: the file is empty or cut short. It is moved aside, or the next save
    // would make it the backup in place of the good one.
    plan = config_recovery_plan(CONFIG_LOAD_CORRUPT, true);
    TEST_ASSERT_TRUE(plan.load_bak);
    TEST_ASSERT_TRUE(plan.set_aside);

    // A card error reading it: the backup now, the file itself left alone (it may be fine).
    plan = config_recovery_plan(CONFIG_LOAD_ERROR, true);
    TEST_ASSERT_TRUE(plan.load_bak);
    TEST_ASSERT_FALSE(plan.set_aside);
}

void test_config_recovery_without_a_backup_changes_nothing(void) {
    config_load_result_t results[] = { CONFIG_LOAD_MISSING, CONFIG_LOAD_CORRUPT, CONFIG_LOAD_ERROR };
    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); i++) {
        config_recovery_t plan = config_recovery_plan(results[i], false);
        // The defaults then, as before; the unusable file stays for the user to look at.
        TEST_ASSERT_FALSE(plan.load_bak);
        TEST_ASSERT_FALSE(plan.set_aside);
    }
}

void test_config_recovery_path(void) {
    char out[24];
    TEST_ASSERT_TRUE(config_recovery_path(out, sizeof(out), "/sdcard/config.json", ".bak"));
    TEST_ASSERT_EQUAL_STRING("/sdcard/config.json.bak", out);
    // 23 characters need 24 bytes: exactly full fits, a byte less does not, and out is empty.
    TEST_ASSERT_TRUE(config_recovery_path(out, 24, "/sdcard/config.json", ".bak"));
    TEST_ASSERT_FALSE(config_recovery_path(out, 23, "/sdcard/config.json", ".bak"));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_FALSE(config_recovery_path(out, 0, "a", ".bak"));
}

// config_load_from_sd() checks the size before it allocates: ftell() -1 would have been malloc(0)
// and a write before the buffer.
void test_config_recovery_size_check(void) {
    TEST_ASSERT_EQUAL(CONFIG_LOAD_ERROR, config_recovery_size_check(-1));
    TEST_ASSERT_EQUAL(CONFIG_LOAD_ERROR, config_recovery_size_check(-5));
    TEST_ASSERT_EQUAL(CONFIG_LOAD_CORRUPT, config_recovery_size_check(0));
    TEST_ASSERT_EQUAL(CONFIG_LOAD_OK, config_recovery_size_check(1));
    TEST_ASSERT_EQUAL(CONFIG_LOAD_OK, config_recovery_size_check(4096));
    // An unreadable size loads the backup and leaves the file; an empty file is set aside.
    config_recovery_t plan = config_recovery_plan(config_recovery_size_check(-1), true);
    TEST_ASSERT_TRUE(plan.load_bak);
    TEST_ASSERT_FALSE(plan.set_aside);
    plan = config_recovery_plan(config_recovery_size_check(0), true);
    TEST_ASSERT_TRUE(plan.load_bak);
    TEST_ASSERT_TRUE(plan.set_aside);
}
