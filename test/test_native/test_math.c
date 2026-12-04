#include <unity.h>

static int add(int a, int b) {
    return a + b;
}

void setUp(void) {
}
void tearDown(void) {
}

void test_add(void) {
    TEST_ASSERT_EQUAL_INT(3, add(1, 2));
}

// test_recording_csv.c
void test_header_is_unchanged(void);
void test_row_without_events(void);
void test_row_has_as_many_columns_as_the_header(void);
void test_serial_line_is_the_readings_columns(void);
void test_event_names(void);
void test_user_mark_bits(void);
void test_user_mark_names(void);
void test_marks_follow_events_in_one_row(void);

// test_auto_record.c
void test_ar_session_start_starts_a_recording(void);
void test_ar_boot_in_automatic_is_not_a_session_start(void);
void test_ar_setting_off_starts_nothing(void);
void test_ar_plugin_control_alone_starts_nothing(void);
void test_ar_return_to_manual_keeps_recording_for_the_post_roll(void);
void test_ar_post_roll_ends_one_step_late_not_early(void);
void test_ar_automatic_again_in_the_post_roll_continues_the_same_recording(void);
void test_ar_session_moving_to_plugin_control_keeps_its_recording(void);
void test_ar_plugin_control_in_the_post_roll_neither_ends_nor_extends_it(void);
void test_ar_automatic_from_plugin_in_the_post_roll_continues_the_recording(void);
void test_ar_stop_by_hand_in_the_session_wins(void);
void test_ar_stop_by_hand_in_the_post_roll_wins(void);
void test_ar_recording_by_hand_is_left_alone(void);
void test_ar_restart_by_hand_makes_it_a_recording_by_hand(void);
void test_ar_failed_start_is_tried_once_per_session(void);
void test_ar_recording_lost_to_an_error_is_not_finished_later(void);
void test_ar_close_that_was_not_reported_cannot_finish_a_later_recording(void);
void test_ar_setting_turned_off_in_the_session_still_gives_the_post_roll(void);
void test_ar_clock_wrap_in_the_post_roll(void);
void test_ar_post_roll_is_three_minutes(void);

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_add);
    RUN_TEST(test_header_is_unchanged);
    RUN_TEST(test_row_without_events);
    RUN_TEST(test_row_has_as_many_columns_as_the_header);
    RUN_TEST(test_serial_line_is_the_readings_columns);
    RUN_TEST(test_event_names);
    RUN_TEST(test_user_mark_bits);
    RUN_TEST(test_user_mark_names);
    RUN_TEST(test_marks_follow_events_in_one_row);
    RUN_TEST(test_ar_session_start_starts_a_recording);
    RUN_TEST(test_ar_boot_in_automatic_is_not_a_session_start);
    RUN_TEST(test_ar_setting_off_starts_nothing);
    RUN_TEST(test_ar_plugin_control_alone_starts_nothing);
    RUN_TEST(test_ar_return_to_manual_keeps_recording_for_the_post_roll);
    RUN_TEST(test_ar_post_roll_ends_one_step_late_not_early);
    RUN_TEST(test_ar_automatic_again_in_the_post_roll_continues_the_same_recording);
    RUN_TEST(test_ar_session_moving_to_plugin_control_keeps_its_recording);
    RUN_TEST(test_ar_plugin_control_in_the_post_roll_neither_ends_nor_extends_it);
    RUN_TEST(test_ar_automatic_from_plugin_in_the_post_roll_continues_the_recording);
    RUN_TEST(test_ar_stop_by_hand_in_the_session_wins);
    RUN_TEST(test_ar_stop_by_hand_in_the_post_roll_wins);
    RUN_TEST(test_ar_recording_by_hand_is_left_alone);
    RUN_TEST(test_ar_restart_by_hand_makes_it_a_recording_by_hand);
    RUN_TEST(test_ar_failed_start_is_tried_once_per_session);
    RUN_TEST(test_ar_recording_lost_to_an_error_is_not_finished_later);
    RUN_TEST(test_ar_close_that_was_not_reported_cannot_finish_a_later_recording);
    RUN_TEST(test_ar_setting_turned_off_in_the_session_still_gives_the_post_roll);
    RUN_TEST(test_ar_clock_wrap_in_the_post_roll);
    RUN_TEST(test_ar_post_roll_is_three_minutes);
    return UNITY_END();
}
