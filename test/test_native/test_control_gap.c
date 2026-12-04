/**
 * The longest gap between control steps (src/util/control_gap.c).
 */
#include "../../src/util/control_gap.c"

#include <unity.h>

void test_control_gap(void) {
    control_gap_t g = CONTROL_GAP_INIT;

    // Before the first step (time 0) nothing counts, however long the start-up takes.
    TEST_ASSERT_FALSE(control_gap_step(&g, 0));
    TEST_ASSERT_FALSE(control_gap_step(&g, 0));
    TEST_ASSERT_EQUAL_UINT32(0, g.max_gap_ms);
    // The first step only starts the measurement: a step at 4000 ms is no 4 s gap.
    TEST_ASSERT_FALSE(control_gap_step(&g, 4000));
    TEST_ASSERT_EQUAL_UINT32(0, g.max_gap_ms);

    // Passes of the loop without a new step change nothing.
    TEST_ASSERT_FALSE(control_gap_step(&g, 4000));
    // Steps 30 ms apart, then a 250 ms stall, then 30 ms again.
    TEST_ASSERT_TRUE(control_gap_step(&g, 4030));
    TEST_ASSERT_EQUAL_UINT32(30, g.max_gap_ms);
    TEST_ASSERT_EQUAL_UINT32(4030, g.max_at_ms);
    TEST_ASSERT_FALSE(control_gap_step(&g, 4060));
    TEST_ASSERT_TRUE(control_gap_step(&g, 4310));
    TEST_ASSERT_FALSE(control_gap_step(&g, 4340));
    TEST_ASSERT_EQUAL_UINT32(250, g.max_gap_ms);
    TEST_ASSERT_EQUAL_UINT32(4310, g.max_at_ms);
    // An equal gap does not move the time of the longest.
    TEST_ASSERT_FALSE(control_gap_step(&g, 4590));
    TEST_ASSERT_EQUAL_UINT32(4310, g.max_at_ms);

    // A reset forgets the longest; the next gap counts from the last step seen.
    control_gap_reset(&g);
    TEST_ASSERT_EQUAL_UINT32(0, g.max_gap_ms);
    TEST_ASSERT_EQUAL_UINT32(0, g.max_at_ms);
    TEST_ASSERT_TRUE(control_gap_step(&g, 4630));
    TEST_ASSERT_EQUAL_UINT32(40, g.max_gap_ms);

    // Across the 32-bit wrap of the millisecond time (49.7 days).
    control_gap_t w = CONTROL_GAP_INIT;
    control_gap_step(&w, 0xFFFFFFF0u);
    TEST_ASSERT_TRUE(control_gap_step(&w, 0x00000020u));
    TEST_ASSERT_EQUAL_UINT32(0x30, w.max_gap_ms);
    TEST_ASSERT_EQUAL_UINT32(0x20, w.max_at_ms);
}
