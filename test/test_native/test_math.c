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

// test_json_scan.c
void test_json_depth_of_ordinary_commands(void);
void test_json_depth_ignores_brackets_inside_strings(void);
void test_json_depth_of_a_frame_full_of_brackets(void);
void test_json_depth_counts_the_deepest_point_not_the_total(void);
void test_json_check_accepts_well_formed_json(void);
void test_json_check_refuses_broken_json(void);
void test_json_check_can_require_an_object(void);
void test_json_check_stops_at_its_depth_limit(void);
void test_json_check_tracks_objects_and_arrays_at_every_depth(void);
void test_json_check_stays_failed(void);
// end of test_json_scan.c

// test_redact.c
void test_redact_config_get_prints_stars(void);
void test_redact_every_occurrence(void);
void test_redact_short_password_gets_as_many_stars_as_it_had(void);
void test_redact_without_a_password_changes_nothing(void);
void test_redact_config_list_hides_the_member_whatever_it_holds(void);
void test_redact_member_with_escaped_quotes(void);
void test_redact_member_cut_off_by_the_size_limit(void);
void test_redact_other_members_are_left_alone(void);
void test_redact_password_cut_off_by_the_size_limit(void);
void test_redact_mentions_secret_in_any_form(void);
// end of test_redact.c

// test_config_schema.c
void test_schema_lists_every_setting_once(void);
void test_schema_types_and_defaults_come_from_the_list(void);
void test_schema_storage_matches_the_config_struct(void);
void test_schema_units_come_from_the_key(void);
void test_schema_only_the_wifi_password_is_secret(void);
void test_schema_every_help_text_belongs_to_a_setting(void);
void test_schema_no_help_text_is_left_out(void);
void test_schema_json_for_each_type(void);
void test_schema_json_never_shows_a_value_for_the_password(void);
void test_schema_json_names_enum_values_only_when_they_fit_the_range(void);
void test_schema_json_help_is_included_and_escaped(void);
void test_schema_json_reports_a_buffer_that_is_too_small(void);
void test_schema_every_setting_fits_one_page_with_its_help(void);
// end of test_config_schema.c

// test_control_report.c
void test_report_denial_reason_names(void);
void test_report_control_state_names(void);
void test_report_cooldown_left_counts_down(void);
void test_report_cooldown_left_without_any_cooldown(void);
void test_report_cooldown_started_just_after_the_sample_time(void);
void test_report_cooldown_left_across_the_clock_wrap(void);
void test_report_cooldown_left_of_a_very_long_cooldown(void);
// end of test_control_report.c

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

// test_calibrate.c
void test_cal_rest_gives_median_and_spread(void);
void test_cal_rest_lasts_eight_seconds(void);
void test_cal_rest_ignores_a_stray_reading(void);
void test_cal_quiet_sensor_uses_the_smallest_rise(void);
void test_cal_no_readings_fails(void);
void test_cal_readings_faster_than_the_buffer_spacing(void);
void test_cal_three_squeezes_give_the_median_height(void);
void test_cal_small_ripple_is_not_a_squeeze(void);
void test_cal_one_reading_spike_is_not_a_squeeze(void);
void test_cal_no_squeeze_times_out(void);
void test_cal_each_squeeze_has_its_own_time(void);
void test_cal_squeeze_held_too_long_fails(void);
void test_cal_times_out_without_readings(void);
void test_cal_motor_is_never_wanted_without_the_answer(void);
void test_cal_motor_answer_is_refused_outside_its_screen(void);
void test_cal_motor_answer_is_refused_just_after_the_screen_appears(void);
void test_cal_motor_runs_three_seconds_and_gives_its_noise(void);
void test_cal_motor_ends_by_time_without_readings(void);
void test_cal_motor_run_up_is_left_out_of_the_noise(void);
void test_cal_motor_stop_goes_to_the_result_without_motor_noise(void);
void test_cal_every_way_out_of_the_motor_check_stops_the_motor(void);
void test_cal_motor_is_wanted_in_no_other_phase(void);
void test_cal_suggested_limit_is_the_squeeze_times_the_percentage(void);
void test_cal_suggested_limit_stays_in_the_menu_range(void);
void test_cal_noise_is_the_larger_of_rest_and_motor(void);
void test_cal_warns_when_three_squeezes_do_not_fit_under_the_ceiling(void);
void test_cal_warns_when_noise_is_over_half_the_gate(void);
void test_cal_apply_is_refused_just_after_the_result_appears(void);
void test_cal_begin_needs_the_first_screen_and_a_buffer(void);
void test_cal_remaining_time(void);
void test_cal_clock_wrap(void);

// test_ble_links.c
void test_bl_normal_connection_counts_until_released(void);
void test_bl_failed_attempts_leave_nothing(void);
void test_bl_given_up_then_late_error_frees_the_peer(void);
void test_bl_given_up_then_late_link_is_counted_until_released(void);
void test_bl_given_up_without_any_result_is_freed_at_stop(void);
void test_bl_result_just_before_giving_up_wins(void);
void test_bl_late_result_while_another_attempt_is_awaited(void);
void test_bl_stop_with_a_queued_release_and_a_link_without_disconnect(void);
void test_bl_late_release_does_not_uncount_a_new_link(void);
void test_bl_repeated_or_unknown_disconnect_is_not_counted(void);
void test_bl_link_without_a_peer_just_ends(void);
void test_bl_only_the_latest_abandoned_peer_is_tracked(void);
void test_bl_table_holds_the_stack_maximum(void);

// test_arousal_limit.c
void test_arousal_limit_off_is_unchanged(void);
void test_arousal_limit_floor_value(void);
void test_arousal_limit_floor_holds_offset(void);
void test_arousal_limit_floor_properties(void);

// test_toast_state.c
void test_toast_same_task_replaces_its_toast(void);
void test_toast_other_task_does_not_overwrite_a_refusal(void);
void test_toast_ui_does_not_overwrite_a_plugin_message(void);
void test_toast_waiting_toasts_show_in_order_of_arrival(void);
void test_toast_task_replaces_its_waiting_toast_in_place(void);
void test_toast_blocking_goes_ahead_of_a_dismissable_toast_which_returns(void);
void test_toast_blocking_does_not_displace_another_blocking_toast(void);
void test_toast_clear_only_removes_the_callers_toast(void);
void test_toast_clear_does_not_run_the_close_handler(void);
void test_toast_append_and_progress_reach_the_callers_toast_only(void);
void test_toast_append_without_a_toast_starts_one(void);
void test_toast_text_is_cut_at_the_limit(void);
void test_toast_multiline_waits_and_returns_like_any_other(void);
void test_toast_line_is_bounded_and_the_shown_toast_survives_overflow(void);
void test_toast_empty_waiting_toast_does_not_hold_up_the_line(void);
void test_toast_dismiss_hands_back_the_close_handler_once(void);
void test_toast_wrap_long_word_stays_within_the_line_buffer(void);
void test_toast_wrap_never_exceeds_the_line_and_loses_no_text(void);
void test_toast_wrap_matches_the_old_layout_where_that_was_sound(void);

// test_config_rename.c
void test_rename_every_old_key_keeps_its_value_and_type(void);
void test_rename_false_and_out_of_range_values_are_carried_as_they_are(void);
void test_rename_new_key_wins_when_both_are_present(void);
void test_rename_current_file_is_left_alone(void);
void test_rename_ignores_anything_but_an_object(void);

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_add);
    // test_control_report.c
    RUN_TEST(test_report_denial_reason_names);
    RUN_TEST(test_report_control_state_names);
    RUN_TEST(test_report_cooldown_left_counts_down);
    RUN_TEST(test_report_cooldown_left_without_any_cooldown);
    RUN_TEST(test_report_cooldown_started_just_after_the_sample_time);
    RUN_TEST(test_report_cooldown_left_across_the_clock_wrap);
    RUN_TEST(test_report_cooldown_left_of_a_very_long_cooldown);
    // end of test_control_report.c
    // test_config_schema.c
    RUN_TEST(test_schema_lists_every_setting_once);
    RUN_TEST(test_schema_types_and_defaults_come_from_the_list);
    RUN_TEST(test_schema_storage_matches_the_config_struct);
    RUN_TEST(test_schema_units_come_from_the_key);
    RUN_TEST(test_schema_only_the_wifi_password_is_secret);
    RUN_TEST(test_schema_every_help_text_belongs_to_a_setting);
    RUN_TEST(test_schema_no_help_text_is_left_out);
    RUN_TEST(test_schema_json_for_each_type);
    RUN_TEST(test_schema_json_never_shows_a_value_for_the_password);
    RUN_TEST(test_schema_json_names_enum_values_only_when_they_fit_the_range);
    RUN_TEST(test_schema_json_help_is_included_and_escaped);
    RUN_TEST(test_schema_json_reports_a_buffer_that_is_too_small);
    RUN_TEST(test_schema_every_setting_fits_one_page_with_its_help);
    // end of test_config_schema.c
    // test_config_rename.c
    RUN_TEST(test_rename_every_old_key_keeps_its_value_and_type);
    RUN_TEST(test_rename_false_and_out_of_range_values_are_carried_as_they_are);
    RUN_TEST(test_rename_new_key_wins_when_both_are_present);
    RUN_TEST(test_rename_current_file_is_left_alone);
    RUN_TEST(test_rename_ignores_anything_but_an_object);
    // end of test_config_rename.c
    // test_redact.c
    RUN_TEST(test_redact_config_get_prints_stars);
    RUN_TEST(test_redact_every_occurrence);
    RUN_TEST(test_redact_short_password_gets_as_many_stars_as_it_had);
    RUN_TEST(test_redact_without_a_password_changes_nothing);
    RUN_TEST(test_redact_config_list_hides_the_member_whatever_it_holds);
    RUN_TEST(test_redact_member_with_escaped_quotes);
    RUN_TEST(test_redact_member_cut_off_by_the_size_limit);
    RUN_TEST(test_redact_other_members_are_left_alone);
    RUN_TEST(test_redact_password_cut_off_by_the_size_limit);
    RUN_TEST(test_redact_mentions_secret_in_any_form);
    // end of test_redact.c
    // test_json_scan.c
    RUN_TEST(test_json_depth_of_ordinary_commands);
    RUN_TEST(test_json_depth_ignores_brackets_inside_strings);
    RUN_TEST(test_json_depth_of_a_frame_full_of_brackets);
    RUN_TEST(test_json_depth_counts_the_deepest_point_not_the_total);
    RUN_TEST(test_json_check_accepts_well_formed_json);
    RUN_TEST(test_json_check_refuses_broken_json);
    RUN_TEST(test_json_check_can_require_an_object);
    RUN_TEST(test_json_check_stops_at_its_depth_limit);
    RUN_TEST(test_json_check_tracks_objects_and_arrays_at_every_depth);
    RUN_TEST(test_json_check_stays_failed);
    // end of test_json_scan.c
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
    RUN_TEST(test_cal_rest_gives_median_and_spread);
    RUN_TEST(test_cal_rest_lasts_eight_seconds);
    RUN_TEST(test_cal_rest_ignores_a_stray_reading);
    RUN_TEST(test_cal_quiet_sensor_uses_the_smallest_rise);
    RUN_TEST(test_cal_no_readings_fails);
    RUN_TEST(test_cal_readings_faster_than_the_buffer_spacing);
    RUN_TEST(test_cal_three_squeezes_give_the_median_height);
    RUN_TEST(test_cal_small_ripple_is_not_a_squeeze);
    RUN_TEST(test_cal_one_reading_spike_is_not_a_squeeze);
    RUN_TEST(test_cal_no_squeeze_times_out);
    RUN_TEST(test_cal_each_squeeze_has_its_own_time);
    RUN_TEST(test_cal_squeeze_held_too_long_fails);
    RUN_TEST(test_cal_times_out_without_readings);
    RUN_TEST(test_cal_motor_is_never_wanted_without_the_answer);
    RUN_TEST(test_cal_motor_answer_is_refused_outside_its_screen);
    RUN_TEST(test_cal_motor_answer_is_refused_just_after_the_screen_appears);
    RUN_TEST(test_cal_motor_runs_three_seconds_and_gives_its_noise);
    RUN_TEST(test_cal_motor_ends_by_time_without_readings);
    RUN_TEST(test_cal_motor_run_up_is_left_out_of_the_noise);
    RUN_TEST(test_cal_motor_stop_goes_to_the_result_without_motor_noise);
    RUN_TEST(test_cal_every_way_out_of_the_motor_check_stops_the_motor);
    RUN_TEST(test_cal_motor_is_wanted_in_no_other_phase);
    RUN_TEST(test_cal_suggested_limit_is_the_squeeze_times_the_percentage);
    RUN_TEST(test_cal_suggested_limit_stays_in_the_menu_range);
    RUN_TEST(test_cal_noise_is_the_larger_of_rest_and_motor);
    RUN_TEST(test_cal_warns_when_three_squeezes_do_not_fit_under_the_ceiling);
    RUN_TEST(test_cal_warns_when_noise_is_over_half_the_gate);
    RUN_TEST(test_cal_apply_is_refused_just_after_the_result_appears);
    RUN_TEST(test_cal_begin_needs_the_first_screen_and_a_buffer);
    RUN_TEST(test_cal_remaining_time);
    RUN_TEST(test_cal_clock_wrap);
    RUN_TEST(test_bl_normal_connection_counts_until_released);
    RUN_TEST(test_bl_failed_attempts_leave_nothing);
    RUN_TEST(test_bl_given_up_then_late_error_frees_the_peer);
    RUN_TEST(test_bl_given_up_then_late_link_is_counted_until_released);
    RUN_TEST(test_bl_given_up_without_any_result_is_freed_at_stop);
    RUN_TEST(test_bl_result_just_before_giving_up_wins);
    RUN_TEST(test_bl_late_result_while_another_attempt_is_awaited);
    RUN_TEST(test_bl_stop_with_a_queued_release_and_a_link_without_disconnect);
    RUN_TEST(test_bl_late_release_does_not_uncount_a_new_link);
    RUN_TEST(test_bl_repeated_or_unknown_disconnect_is_not_counted);
    RUN_TEST(test_bl_link_without_a_peer_just_ends);
    RUN_TEST(test_bl_only_the_latest_abandoned_peer_is_tracked);
    RUN_TEST(test_bl_table_holds_the_stack_maximum);
    RUN_TEST(test_toast_same_task_replaces_its_toast);
    RUN_TEST(test_toast_other_task_does_not_overwrite_a_refusal);
    RUN_TEST(test_toast_ui_does_not_overwrite_a_plugin_message);
    RUN_TEST(test_toast_waiting_toasts_show_in_order_of_arrival);
    RUN_TEST(test_toast_task_replaces_its_waiting_toast_in_place);
    RUN_TEST(test_toast_blocking_goes_ahead_of_a_dismissable_toast_which_returns);
    RUN_TEST(test_toast_blocking_does_not_displace_another_blocking_toast);
    RUN_TEST(test_toast_clear_only_removes_the_callers_toast);
    RUN_TEST(test_toast_clear_does_not_run_the_close_handler);
    RUN_TEST(test_toast_append_and_progress_reach_the_callers_toast_only);
    RUN_TEST(test_toast_append_without_a_toast_starts_one);
    RUN_TEST(test_toast_text_is_cut_at_the_limit);
    RUN_TEST(test_toast_multiline_waits_and_returns_like_any_other);
    RUN_TEST(test_toast_line_is_bounded_and_the_shown_toast_survives_overflow);
    RUN_TEST(test_toast_empty_waiting_toast_does_not_hold_up_the_line);
    RUN_TEST(test_toast_dismiss_hands_back_the_close_handler_once);
    RUN_TEST(test_toast_wrap_long_word_stays_within_the_line_buffer);
    RUN_TEST(test_toast_wrap_never_exceeds_the_line_and_loses_no_text);
    RUN_TEST(test_toast_wrap_matches_the_old_layout_where_that_was_sound);
    RUN_TEST(test_arousal_limit_off_is_unchanged);
    RUN_TEST(test_arousal_limit_floor_value);
    RUN_TEST(test_arousal_limit_floor_holds_offset);
    RUN_TEST(test_arousal_limit_floor_properties);
    return UNITY_END();
}
