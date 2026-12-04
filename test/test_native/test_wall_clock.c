/**
 * The wall clock (src/util/wall_clock.c): which time_zone strings are taken, which times the clock
 * may be set to, and the names of recordings.
 */
#include "../../src/util/wall_clock.c"

#include <string.h>
#include <unity.h>

// logList and logGet take a name only if this passes (src/util/transfer.c, in test_transfer.c).
bool transfer_valid_log_name(const char* name);

void test_wall_clock_tz_valid(void) {
    static const char* const good[] = {
        "UTC0", "GMT0", "EST5", "PST8PDT", "PST8PDT,M3.2.0,M11.1.0", "EST5EDT,M3.2.0/2,M11.1.0/2:00",
        "CET-1CEST,M3.5.0,M10.5.0/3", "GMT0BST,M3.5.0/1,M10.5.0", "AEST-10AEDT,M10.1.0,M4.1.0/3",
        "NZST-12NZDT,M9.5.0,M4.1.0/3", "IST-5:30", "<+0530>-5:30", "<-03>3", "<+1245>-12:45<+1345>,M9.5.0/2:45,M4.1.0/3:45",
        "IST-2IDT,M3.4.4/26,M10.5.0", "MSK-3", "HST10", "WART4WARST,J1/0,J365/25", "ABC+1:02:03",
        "XYZ1DEF0,0,365", "ABCDEFGHIJ1",
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        TEST_ASSERT_TRUE_MESSAGE(wall_clock_tz_valid(good[i]), good[i]);
    }

    static const char* const bad[] = {
        NULL, "", "UTC", "8", "PST 8", " PST8", "PST8 ", "PS8", "ABCDEFGHIJK1", "<AB>1", "<ABC1",
        "PST25", "PST8:60", "PST8:5", "PST8:00:60", "PST008", "PST8PDT,", "PST8PDT,M3.2.0",
        "PST8PDT,M3.2.0,", "PST8PDT,M13.2.0,M11.1.0", "PST8PDT,M3.6.0,M11.1.0",
        "PST8PDT,M3.2.7,M11.1.0", "PST8PDT,M0.2.0,M11.1.0", "PST8PDT,J0,J365", "PST8PDT,366,0",
        "PST8PDT,M3.2.0/168,M11.1.0", "PST8PDT,M3.2.0/-1,M11.1.0", "PST8PDT,M3.2.0,M11.1.0,M1.1.0",
        "PST8PDT;M3.2.0,M11.1.0", "../config.json", "PST8\n", "UTC0\xc3\xa9", "Europe/Berlin",
        "PST8PDT,M3.2.0,M11.1.0x", "PST8P", "<ABC>",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        TEST_ASSERT_FALSE_MESSAGE(wall_clock_tz_valid(bad[i]), bad[i] ? bad[i] : "NULL");
    }

    // Up to WALL_CLOCK_TZ_MAX characters, which config_t.time_zone holds: 63 taken, 64 not.
    const char* longest = "<ABCDEFGHIJ>-12:45:00<ABCDEFGHIJ>-13:45:00,M10.5.0/123,M4.1.0/3";
    TEST_ASSERT_EQUAL(WALL_CLOCK_TZ_MAX, strlen(longest));
    TEST_ASSERT_TRUE(wall_clock_tz_valid(longest));
    const char* too_long = "<ABCDEFGHIJ>-12:45:00<ABCDEFGHIJ>-13:45:00,M10.5.0/123,M4.1.0/13";
    TEST_ASSERT_EQUAL(WALL_CLOCK_TZ_MAX + 1, strlen(too_long));
    TEST_ASSERT_FALSE(wall_clock_tz_valid(too_long));
}

void test_wall_clock_epoch_valid(void) {
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(0));
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(-1));
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(8)); // 1970-01-01 00:00:08, a clock never set
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(1735689599)); // 2024-12-31 23:59:59
    TEST_ASSERT_TRUE(wall_clock_epoch_valid(1735689600));  // 2025-01-01 00:00:00
    TEST_ASSERT_TRUE(wall_clock_epoch_valid(1796400000));  // 2026-12
    TEST_ASSERT_TRUE(wall_clock_epoch_valid(2147483647));  // the last second of a 32-bit time_t
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(2147483648LL));
    TEST_ASSERT_FALSE(wall_clock_epoch_valid(4102444800LL));
}

void test_wall_clock_recording_name(void) {
    char out[64];
    struct tm local = { 0 };
    local.tm_year = 2026 - 1900;
    local.tm_mon = 11;
    local.tm_mday = 4;
    local.tm_hour = 18;
    local.tm_min = 49;
    local.tm_sec = 9;

    // With the clock set: the name the device always used.
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), &local, 7, 345, 0));
    TEST_ASSERT_EQUAL_STRING("log-20261204-184909.csv", out);
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), &local, 7, 345, 2));
    TEST_ASSERT_EQUAL_STRING("log-20261204-184909-2.csv", out);

    // Without: the boot number and the seconds since the start, never 1970.
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), NULL, 12, 345, 0));
    TEST_ASSERT_EQUAL_STRING("log-boot12-000345.csv", out);
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), NULL, 0, 0, 9));
    TEST_ASSERT_EQUAL_STRING("log-boot0-000000-9.csv", out);
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), NULL, 4294967295u, 4294967295u, 9));
    TEST_ASSERT_EQUAL_STRING("log-boot4294967295-4294967295-9.csv", out);
    TEST_ASSERT_TRUE(transfer_valid_log_name(out));
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), NULL, 12, 345, 0));
    TEST_ASSERT_TRUE(transfer_valid_log_name(out));
    TEST_ASSERT_TRUE(wall_clock_recording_name(out, sizeof(out), &local, 7, 345, 9));
    TEST_ASSERT_TRUE(transfer_valid_log_name(out));

    // Attempts stop at 9; a name that does not fit is not cut short.
    TEST_ASSERT_FALSE(wall_clock_recording_name(out, sizeof(out), NULL, 1, 1, 10));
    TEST_ASSERT_EQUAL_STRING("", out);
    char small[22];
    TEST_ASSERT_TRUE(wall_clock_recording_name(small, sizeof(small), NULL, 12, 345, 0)); // 21+1
    TEST_ASSERT_FALSE(wall_clock_recording_name(small, sizeof(small), NULL, 123, 345, 0));
    TEST_ASSERT_EQUAL_STRING("", small);
}
