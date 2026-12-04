/**
 * When the WebSocket restart command may restart the device (src/util/restart_policy.c).
 */
#include "../../src/util/restart_policy.c"

#include <unity.h>

void test_restart_policy_check(void) {
    // Manual mode with the motor off: go.
    TEST_ASSERT_EQUAL(RESTART_POLICY_GO, restart_policy_check(false, true, 0));

    // Automatic or plugin mode (not manual), whatever the motor does: refused.
    TEST_ASSERT_EQUAL(RESTART_POLICY_SESSION_ACTIVE, restart_policy_check(false, false, 0));
    TEST_ASSERT_EQUAL(RESTART_POLICY_SESSION_ACTIVE, restart_policy_check(false, false, 255));
    // Manual mode with the motor on, even slowly: refused.
    TEST_ASSERT_EQUAL(RESTART_POLICY_SESSION_ACTIVE, restart_policy_check(false, true, 1));
    TEST_ASSERT_EQUAL(RESTART_POLICY_SESSION_ACTIVE, restart_policy_check(false, true, 255));

    // Already accepted: it happens anyway, so a second request is told so in any state.
    TEST_ASSERT_EQUAL(RESTART_POLICY_PENDING, restart_policy_check(true, true, 0));
    TEST_ASSERT_EQUAL(RESTART_POLICY_PENDING, restart_policy_check(true, false, 0));
    TEST_ASSERT_EQUAL(RESTART_POLICY_PENDING, restart_policy_check(true, true, 200));
}
