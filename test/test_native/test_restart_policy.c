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

void test_restart_policy_recheck(void) {
    // Still manual with the motor off, no update: the restart goes ahead.
    TEST_ASSERT_EQUAL(RESTART_RECHECK_GO, restart_policy_recheck(true, 0, false));

    // A session began while the restart waited (another client's setMode or setMotor, a plugin
    // taking control, the buttons): dropped.
    TEST_ASSERT_EQUAL(RESTART_RECHECK_SESSION_ACTIVE, restart_policy_recheck(false, 0, false));
    TEST_ASSERT_EQUAL(RESTART_RECHECK_SESSION_ACTIVE, restart_policy_recheck(true, 1, false));
    TEST_ASSERT_EQUAL(RESTART_RECHECK_SESSION_ACTIVE, restart_policy_recheck(false, 200, false));

    // The Update menu entered update mode: dropped, whatever else holds (the update stops the
    // motor and restarts the device itself).
    TEST_ASSERT_EQUAL(RESTART_RECHECK_UPDATE, restart_policy_recheck(true, 0, true));
    TEST_ASSERT_EQUAL(RESTART_RECHECK_UPDATE, restart_policy_recheck(false, 120, true));
}
