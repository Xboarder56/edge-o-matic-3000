#include "unity.h"
#include "util/arousal_limit.h"
#include <limits.h>
#include <stdint.h>

#include "../../src/util/arousal_limit.c"

// The limit in use as orgasm_control.c worked it out before the floor existed.
static int old_effective(int limit, int offset) {
    int threshold = (int)((unsigned)limit + (unsigned)offset);
    return threshold >= 10 ? threshold : 10;
}

static uint32_t rng_state = 0x1234567u;
static uint32_t rng(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static const int LIMITS[] = { INT_MIN, -1,  0,   1,    9,    10,    11,     15,
                              40,      99,  100, 285,  600,  2048,  65535,  INT_MAX };
static const int OFFSETS[] = { INT_MIN, -70000, -65535, -2048, -600, -591, -590, -589, -300,
                               -299,    -1,     0,      1,     10,   600,  70000, INT_MAX };

// With the setting off (0, the default) every input gives what it gave before.
void test_arousal_limit_off_is_unchanged(void) {
    for (size_t i = 0; i < sizeof(LIMITS) / sizeof(LIMITS[0]); i++) {
        for (size_t j = 0; j < sizeof(OFFSETS) / sizeof(OFFSETS[0]); j++) {
            TEST_ASSERT_EQUAL_INT(
                old_effective(LIMITS[i], OFFSETS[j]), arousal_limit_effective(LIMITS[i], OFFSETS[j], 0)
            );
        }
    }

    // Every limit the menu can set, with every offset that could matter around it.
    for (int limit = 10; limit <= 2048; limit++) {
        for (int offset = -limit - 20; offset <= 20; offset++) {
            TEST_ASSERT_EQUAL_INT(old_effective(limit, offset), arousal_limit_effective(limit, offset, 0));
        }
    }

    for (int n = 0; n < 200000; n++) {
        int limit = (int)rng();
        int offset = (int)rng();
        if (n & 1) limit = (int)(rng() % 65536);
        if (n & 2) offset = (int)(rng() % 140000) - 70000;
        TEST_ASSERT_EQUAL_INT(old_effective(limit, offset), arousal_limit_effective(limit, offset, 0));
        // A negative setting (not reachable through the config check) is off as well.
        TEST_ASSERT_EQUAL_INT(old_effective(limit, offset), arousal_limit_effective(limit, offset, -5));
    }
}

void test_arousal_limit_floor_value(void) {
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(600, 0));
    TEST_ASSERT_EQUAL_INT(60, arousal_limit_floor(600, 10));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_floor(600, 50));
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_floor(600, 100));
    TEST_ASSERT_EQUAL_INT(142, arousal_limit_floor(285, 50)); // rounds down
    TEST_ASSERT_EQUAL_INT(28, arousal_limit_floor(285, 10));

    // Never below the old minimum, however small the limit or the percentage.
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(10, 100));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(15, 50));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(99, 10));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(100, 10));
    TEST_ASSERT_EQUAL_INT(11, arousal_limit_floor(110, 10));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(0, 100));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(-600, 100));

    // Out of range percentages (a menu or a plugin can write the field without the config check).
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_floor(600, 101));
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_floor(600, INT_MAX));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(600, -1));
    TEST_ASSERT_EQUAL_INT(10, arousal_limit_floor(600, INT_MIN));

    // No overflow at the top of the range.
    TEST_ASSERT_EQUAL_INT(65535, arousal_limit_floor(65535, 100));
    TEST_ASSERT_EQUAL_INT(INT_MAX, arousal_limit_floor(INT_MAX, 100));
    TEST_ASSERT_EQUAL_INT(INT_MAX / 2, arousal_limit_floor(INT_MAX, 50));
}

void test_arousal_limit_floor_holds_offset(void) {
    // Limit 600, floor 50 %: an offset can lower the limit in use to 300 and no further.
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_effective(600, 0, 50));
    TEST_ASSERT_EQUAL_INT(500, arousal_limit_effective(600, -100, 50));
    TEST_ASSERT_EQUAL_INT(301, arousal_limit_effective(600, -299, 50));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_effective(600, -300, 50));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_effective(600, -301, 50));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_effective(600, -590, 50));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_effective(600, -100000, 50));
    TEST_ASSERT_EQUAL_INT(300, arousal_limit_effective(600, INT_MIN, 50));

    // Raising is not the floor's business.
    TEST_ASSERT_EQUAL_INT(700, arousal_limit_effective(600, 100, 50));
    TEST_ASSERT_EQUAL_INT(700, arousal_limit_effective(600, 100, 100));
    TEST_ASSERT_EQUAL_INT(70600, arousal_limit_effective(600, 70000, 100));

    // 100 %: a plugin cannot lower the limit at all.
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_effective(600, -1, 100));
    TEST_ASSERT_EQUAL_INT(600, arousal_limit_effective(600, -600, 100));

    // The floor follows the saved limit: the same offset, after the user has halved the limit.
    TEST_ASSERT_EQUAL_INT(400, arousal_limit_effective(600, -200, 50));
    TEST_ASSERT_EQUAL_INT(150, arousal_limit_effective(300, -200, 50));
}

// For any input: never below the floor, never below 10, and where the old result already was at
// or above the floor it is the result.
void test_arousal_limit_floor_properties(void) {
    for (int n = 0; n < 300000; n++) {
        int limit = (n & 1) ? (int)(rng() % 65536) : (int)rng();
        int offset = (n & 2) ? (int)(rng() % 140000) - 70000 : (int)rng();
        int percent = (n & 4) ? (int)(rng() % 101) : (int)rng();

        int floor = arousal_limit_floor(limit, percent);
        int effective = arousal_limit_effective(limit, offset, percent);
        int before = old_effective(limit, offset);

        TEST_ASSERT_TRUE(floor >= 10);
        TEST_ASSERT_TRUE(effective >= floor);
        if (before >= floor) TEST_ASSERT_EQUAL_INT(before, effective);
        if (before < floor) TEST_ASSERT_EQUAL_INT(floor, effective);
        // The floor is never above the saved limit (or 10), so with no offset nothing changes.
        if (limit >= 10) TEST_ASSERT_TRUE(floor <= limit);
        if (limit >= 10) TEST_ASSERT_EQUAL_INT(limit, arousal_limit_effective(limit, 0, percent));
    }
}
