/**
 * How the control loop's state is reported to WebSocket clients (src/util/control_report.c):
 * the readings fields "ctl" and "ctlLeftMs" and the denial event's "reason".
 */
#include "../../src/util/control_report.c"

#include <unity.h>

void test_report_denial_reason_names(void) {
    TEST_ASSERT_EQUAL_STRING("limit", control_over_name(CONTROL_OVER_LIMIT));
    TEST_ASSERT_EQUAL_STRING("earlyStop", control_over_name(CONTROL_OVER_EARLY_STOP));
    TEST_ASSERT_NULL(control_over_name(CONTROL_OVER_NONE));
}

void test_report_control_state_names(void) {
    // The order of oc_control_state_t in orgasm_control.c.
    TEST_ASSERT_EQUAL_STRING("running", control_state_name(0));
    TEST_ASSERT_EQUAL_STRING("cooldown", control_state_name(1));
    TEST_ASSERT_EQUAL_STRING("resuming", control_state_name(2));
    // A corrupted state is what the control loop recovers to.
    TEST_ASSERT_EQUAL_STRING("resuming", control_state_name(3));
    TEST_ASSERT_EQUAL_STRING("resuming", control_state_name(-1));
}

void test_report_cooldown_left_counts_down(void) {
    // Started at 10 s, 1000 ms and 250 ms of random extra time.
    TEST_ASSERT_EQUAL_UINT32(1250, control_cooldown_left_ms(10000, 1000, 250, 10000));
    TEST_ASSERT_EQUAL_UINT32(1249, control_cooldown_left_ms(10000, 1000, 250, 10001));
    TEST_ASSERT_EQUAL_UINT32(250, control_cooldown_left_ms(10000, 1000, 250, 11000));
    TEST_ASSERT_EQUAL_UINT32(1, control_cooldown_left_ms(10000, 1000, 250, 11249));
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(10000, 1000, 250, 11250));
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(10000, 1000, 250, 99999));
}

void test_report_cooldown_left_without_any_cooldown(void) {
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(10000, 0, 0, 10000));
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(10000, 0, 0, 10001));
    // A negative delay (a setting caught between being stored and being checked) is none.
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(10000, -5, 0, 10000));
    TEST_ASSERT_EQUAL_UINT32(30, control_cooldown_left_ms(10000, -5, 30, 10000));
}

void test_report_cooldown_started_just_after_the_sample_time(void) {
    // The control loop read its clock 1 ms after the sample's time and restarted the cooldown
    // then: the whole cooldown is left, not none.
    TEST_ASSERT_EQUAL_UINT32(1250, control_cooldown_left_ms(10001, 1000, 250, 10000));
    TEST_ASSERT_EQUAL_UINT32(1250, control_cooldown_left_ms(10050, 1000, 250, 10000));
}

void test_report_cooldown_left_across_the_clock_wrap(void) {
    // The millisecond clock is 32 bits and wraps after 49 days.
    unsigned long start = 0xFFFFFF00ul; // 256 ms before the wrap
    TEST_ASSERT_EQUAL_UINT32(1000, control_cooldown_left_ms(start, 1000, 0, start));
    TEST_ASSERT_EQUAL_UINT32(744, control_cooldown_left_ms(start, 1000, 0, 0));
    TEST_ASSERT_EQUAL_UINT32(644, control_cooldown_left_ms(start, 1000, 0, 100));
    TEST_ASSERT_EQUAL_UINT32(0, control_cooldown_left_ms(start, 1000, 0, 744));
    // The same on a host where unsigned long is 64 bits and the caller's clock did not wrap.
    TEST_ASSERT_EQUAL_UINT32(
        644, control_cooldown_left_ms(start, 1000, 0, (unsigned long)(0x100000000ull + 100))
    );
}

void test_report_cooldown_left_of_a_very_long_cooldown(void) {
    TEST_ASSERT_EQUAL_UINT32(
        2147483647u, control_cooldown_left_ms(5000, 2147483647L, 0, 5000)
    );
    TEST_ASSERT_EQUAL_UINT32(
        2147483647u + 999u - 1000u, control_cooldown_left_ms(5000, 2147483647L, 999, 6000)
    );
}
