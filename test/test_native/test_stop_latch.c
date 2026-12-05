/**
 * The user stop latch (src/util/stop_latch.c): which actions end a WebSocket "stop", and what a
 * plugin is refused while it holds. doc/WebSocket.md, "stop".
 */
#include "../../src/util/stop_latch.c"

#include <unity.h>

static stop_latch_t latched(void) {
    stop_latch_t l = STOP_LATCH_INIT;
    stop_latch_engage(&l);
    return l;
}

void test_stop_latch_starts_clear_and_allows_plugins(void) {
    // Power-on (and every restart): nothing latched, plugins may take the motor.
    stop_latch_t l = STOP_LATCH_INIT;
    TEST_ASSERT_FALSE(l.latched);
    TEST_ASSERT_EQUAL_UINT32(0, l.seq);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_ALLOWED, stop_latch_plugin(&l));
    TEST_ASSERT_EQUAL(STOP_PLUGIN_ALLOWED, stop_latch_plugin(&l));
}

void test_stop_latch_refuses_plugins_and_logs_once_per_stop(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_EQUAL_UINT32(1, l.seq);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
    for (int i = 0; i < 1000; i++) TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED, stop_latch_plugin(&l));

    // A second stop counts and logs its first refusal again.
    stop_latch_engage(&l);
    TEST_ASSERT_EQUAL_UINT32(2, l.seq);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED, stop_latch_plugin(&l));
}

void test_stop_latch_repeated_stops_stay_latched(void) {
    stop_latch_t l = latched();
    for (int i = 0; i < 10; i++) {
        stop_latch_engage(&l);
        TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_STOP, 1, false));
    }
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_EQUAL_UINT32(11, l.seq);
}

void test_stop_latch_device_input_clears_it(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_BUTTON, 0, false));
    TEST_ASSERT_FALSE(l.latched);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_ALLOWED, stop_latch_plugin(&l));

    l = latched();
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_KNOB, -1, false));
    TEST_ASSERT_FALSE(l.latched);
    l = latched();
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_KNOB, 3, false));
    TEST_ASSERT_FALSE(l.latched);
}

void test_stop_latch_knob_without_a_turn_does_not_clear_it(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input_clears(STOP_INPUT_KNOB, 0, false));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_KNOB, 0, false));
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
}

void test_stop_latch_locked_buttons_do_not_clear_it(void) {
    // The device ignores its buttons and knob while locked: they say nothing about the user.
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_BUTTON, 0, true));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_KNOB, 5, true));
    TEST_ASSERT_TRUE(l.latched);
    // The lock is about the device's own inputs only.
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_SET_MOTOR, 10, true));
}

void test_stop_latch_stop_button_never_clears_it(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_STOP_BUTTON, 0, false));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_STOP_BUTTON, 0, true));
    TEST_ASSERT_TRUE(l.latched);
}

void test_stop_latch_set_mode_clears_only_for_automatic_or_plugin(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_SET_MODE, 0, false)); // manual
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_SET_MODE, 1, false)); // automatic
    TEST_ASSERT_FALSE(l.latched);
    l = latched();
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_SET_MODE, 2, false)); // plugin
    TEST_ASSERT_FALSE(l.latched);
}

void test_stop_latch_set_motor_clears_only_above_zero(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_SET_MOTOR, 0, false));
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_SET_MOTOR, -5, false));
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_SET_MOTOR, 1, false));
    TEST_ASSERT_FALSE(l.latched);
}

void test_stop_latch_settings_and_stop_never_clear_it(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_CONFIG, 0, false));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_CONFIG, 1, false));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_STOP, 0, false));
    TEST_ASSERT_TRUE(l.latched);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
}

void test_stop_latch_input_while_clear_changes_nothing(void) {
    stop_latch_t l = STOP_LATCH_INIT;
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_BUTTON, 0, false));
    TEST_ASSERT_FALSE(stop_latch_input(&l, STOP_INPUT_SET_MOTOR, 200, false));
    TEST_ASSERT_FALSE(l.latched);
    TEST_ASSERT_EQUAL_UINT32(0, l.seq);
}

void test_stop_latch_clears_then_latches_again(void) {
    stop_latch_t l = latched();
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
    TEST_ASSERT_TRUE(stop_latch_input(&l, STOP_INPUT_SET_MODE, 1, false));
    TEST_ASSERT_EQUAL(STOP_PLUGIN_ALLOWED, stop_latch_plugin(&l));
    stop_latch_engage(&l);
    TEST_ASSERT_EQUAL(STOP_PLUGIN_REFUSED_LOG, stop_latch_plugin(&l));
    TEST_ASSERT_EQUAL_UINT32(2, l.seq);
}

void test_stop_latch_input_names(void) {
    TEST_ASSERT_EQUAL_STRING("a button", stop_input_name(STOP_INPUT_BUTTON));
    TEST_ASSERT_EQUAL_STRING("the knob", stop_input_name(STOP_INPUT_KNOB));
    TEST_ASSERT_EQUAL_STRING("setMode", stop_input_name(STOP_INPUT_SET_MODE));
    TEST_ASSERT_EQUAL_STRING("setMotor", stop_input_name(STOP_INPUT_SET_MOTOR));
    TEST_ASSERT_EQUAL_STRING("?", stop_input_name((stop_input_t)99));
    TEST_ASSERT_FALSE(stop_latch_input_clears((stop_input_t)99, 1, false));
}
