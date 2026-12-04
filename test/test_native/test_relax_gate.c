/**
 * The relaxation rule of the orgasm detector (include/util/relax_gate.h, od_relax_gate).
 */
#include "util/relax_gate.h"

#include <unity.h>

void test_relax_gate_off_never_skips(void) {
    long lowest;
    relax_gate_reset(&lowest);
    TEST_ASSERT_FALSE(relax_gate_skip(false, 50, 3, lowest));
    relax_gate_track(&lowest, 400);
    TEST_ASSERT_FALSE(relax_gate_skip(false, 50, 3, lowest));
    TEST_ASSERT_FALSE(relax_gate_skip(false, 0, 255, RELAX_GATE_NONE));
}

void test_relax_gate_counts_only_after_relaxing(void) {
    long lowest;
    relax_gate_reset(&lowest);
    // The first peak of an episode always counts, however high the pressure stayed.
    relax_gate_track(&lowest, 300);
    TEST_ASSERT_FALSE(relax_gate_skip(true, 50, 0, lowest));

    // After a counted peak: a hold with wobbles (never below baseline + 50) is not counted.
    relax_gate_reset(&lowest);
    relax_gate_track(&lowest, 260);
    relax_gate_track(&lowest, 210);
    relax_gate_track(&lowest, 240);
    TEST_ASSERT_TRUE(relax_gate_skip(true, 50, 1, lowest));
    // Exactly at the level is not above it: counted. Below baseline counts too.
    relax_gate_track(&lowest, 50);
    TEST_ASSERT_FALSE(relax_gate_skip(true, 50, 1, lowest));
    relax_gate_reset(&lowest);
    relax_gate_track(&lowest, -20);
    TEST_ASSERT_FALSE(relax_gate_skip(true, 50, 2, lowest));

    // A skipped peak does not reset: the next one is judged on everything since the last counted.
    relax_gate_reset(&lowest);
    relax_gate_track(&lowest, 120);
    TEST_ASSERT_TRUE(relax_gate_skip(true, 50, 4, lowest));
    relax_gate_track(&lowest, 30);
    TEST_ASSERT_FALSE(relax_gate_skip(true, 50, 4, lowest));

    // No reading since the last counted peak: nothing came down, skipped.
    relax_gate_reset(&lowest);
    TEST_ASSERT_TRUE(relax_gate_skip(true, 4095, 1, lowest));
}
