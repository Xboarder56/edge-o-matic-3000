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

static struct tm _tm(int year, int mon, int mday, int hour, int min, int sec) {
    struct tm t = { 0 };
    t.tm_year = year - 1900;
    t.tm_mon = mon - 1;
    t.tm_mday = mday;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_sec = sec;
    return t;
}

void test_wall_clock_iso_local(void) {
    char out[32];
    struct tm t;

    // 1764900000 is 2025-12-05 02:00:00 UTC.
    t = _tm(2025, 12, 5, 2, 0, 0);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 1764900000, &t));
    TEST_ASSERT_EQUAL_STRING("2025-12-05T02:00:00+00:00", out);

    // Pacific standard time, the day before.
    t = _tm(2025, 12, 4, 18, 0, 0);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 1764900000, &t));
    TEST_ASSERT_EQUAL_STRING("2025-12-04T18:00:00-08:00", out);

    // India, half an hour; Chatham, three quarters; across a month and a year.
    t = _tm(2025, 12, 5, 7, 30, 0);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 1764900000, &t));
    TEST_ASSERT_EQUAL_STRING("2025-12-05T07:30:00+05:30", out);
    t = _tm(2026, 1, 1, 13, 45, 59); // 2026-01-01 00:00:59 UTC = 1767225659
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 1767225659, &t));
    TEST_ASSERT_EQUAL_STRING("2026-01-01T13:45:59+13:45", out);
    t = _tm(2024, 2, 29, 23, 59, 59); // a leap day, 2024-03-01 00:59:59 UTC = 1709254799
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 1709254799, &t));
    TEST_ASSERT_EQUAL_STRING("2024-02-29T23:59:59-01:00", out);

    // The last second of a 32-bit time_t, and the clock not set yet (1970).
    t = _tm(2038, 1, 19, 3, 14, 7);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), WALL_CLOCK_VALID_UNTIL, &t));
    TEST_ASSERT_EQUAL_STRING("2038-01-19T03:14:07+00:00", out);
    t = _tm(1970, 1, 1, 0, 0, 42);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), 42, &t));
    TEST_ASSERT_EQUAL_STRING("1970-01-01T00:00:42+00:00", out);

    // Agrees with the host's gmtime() over a spread of times.
    for (int64_t e = 0; e <= WALL_CLOCK_VALID_UNTIL; e += 86400LL * 97 + 3607) {
        time_t tt = (time_t)e;
        struct tm g;
        TEST_ASSERT_NOT_NULL(gmtime_r(&tt, &g));
        TEST_ASSERT_TRUE(wall_clock_iso_local(out, sizeof(out), e, &g));
        TEST_ASSERT_EQUAL_STRING("+00:00", out + 19);
    }

    // Not the local time of that epoch, no time, or too small: nothing.
    t = _tm(2025, 12, 6, 4, 0, 0); // 26 h ahead
    TEST_ASSERT_FALSE(wall_clock_iso_local(out, sizeof(out), 1764900000, &t));
    TEST_ASSERT_EQUAL_STRING("", out);
    t = _tm(2025, 12, 5, 2, 0, 30); // 30 s off
    TEST_ASSERT_FALSE(wall_clock_iso_local(out, sizeof(out), 1764900000, &t));
    TEST_ASSERT_FALSE(wall_clock_iso_local(out, sizeof(out), 1764900000, NULL));
    t = _tm(2025, 12, 5, 2, 0, 0);
    TEST_ASSERT_FALSE(wall_clock_iso_local(out, 25, 1764900000, &t)); // needs 26
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_TRUE(wall_clock_iso_local(out, 26, 1764900000, &t));
}

#include <errno.h>

void test_wall_clock_name_state(void) {
    // stat() found a file: the name is taken, whatever errno holds from before.
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_TAKEN, wall_clock_name_state(0, 0));
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_TAKEN, wall_clock_name_state(0, ENOENT));
    // No such file: free.
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_FREE, wall_clock_name_state(-1, ENOENT));
    // Any other failure is not known to be free: "w+" would empty a file that is there.
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_ERROR, wall_clock_name_state(-1, EIO));
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_ERROR, wall_clock_name_state(-1, ENOMEM));
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_ERROR, wall_clock_name_state(-1, EINVAL));
    TEST_ASSERT_EQUAL(WALL_CLOCK_NAME_ERROR, wall_clock_name_state(-1, 0));
}
