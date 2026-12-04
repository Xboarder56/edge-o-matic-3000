/**
 * record_auto_sessions and its post-roll (src/util/auto_record.c). The tests play the logger's
 * part: they start, finish and close "recordings" as data_logger.c does.
 */
#include "../../src/util/auto_record.c"

#include <limits.h>
#include <unity.h>

#define MANUAL OC_MANUAL_CONTROL
#define AUTO OC_AUTOMAITC_CONTROL
#define PLUGIN OC_PLUGIN_CONTROL
#define POST_ROLL AUTO_RECORD_POST_ROLL_MS

static auto_record_t ar;
static unsigned long now;
static bool enabled;
static bool open;      // a recording is open
static bool sd_ok;     // a start succeeds
static int starts, finishes;

static void reset(void) {
    ar = (auto_record_t)AUTO_RECORD_INIT;
    now = 5000;
    enabled = true;
    open = false;
    sd_ok = true;
    starts = finishes = 0;
}

// One control step in `mode`, `ms` after the previous one, acted on as data_logger.c does.
static auto_record_action_t step(int mode, unsigned long ms) {
    now += ms;
    auto_record_action_t action = auto_record_step(&ar, mode, now, enabled, open);
    if (action == AUTO_RECORD_START) {
        TEST_ASSERT_FALSE_MESSAGE(open, "asked to start while a recording is open");
        starts++;
        open = sd_ok;
        auto_record_started(&ar, open);
    } else if (action == AUTO_RECORD_FINISH) {
        TEST_ASSERT_TRUE_MESSAGE(open, "asked to finish with no recording open");
        TEST_ASSERT_TRUE_MESSAGE(ar.auto_started, "asked to finish a recording it did not start");
        finishes++;
        open = false;
        auto_record_closed(&ar);
    }
    return action;
}

// The user stops the recording (menu), or it ends on an error.
static void close_by_hand(void) {
    open = false;
    auto_record_closed(&ar);
}

// The user starts a recording (menu): data_logger_start_recording() closes any open one first.
static void start_by_hand(void) {
    auto_record_closed(&ar);
    open = true;
}

static void boot_manual(void) {
    reset();
    step(MANUAL, 0);
}

// Manual -> automatic with a recording started for it.
static void start_session(void) {
    boot_manual();
    TEST_ASSERT_EQUAL(AUTO_RECORD_START, step(AUTO, 30));
    TEST_ASSERT_TRUE(open);
}

void test_ar_session_start_starts_a_recording(void) {
    start_session();
    TEST_ASSERT_EQUAL(1, starts);
    // and only once
    for (int i = 0; i < 100; i++) TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30));
    TEST_ASSERT_EQUAL(1, starts);
}

void test_ar_boot_in_automatic_is_not_a_session_start(void) {
    reset();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 0));
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30));
    TEST_ASSERT_EQUAL(0, starts);
}

void test_ar_setting_off_starts_nothing(void) {
    boot_manual();
    enabled = false;
    step(AUTO, 30);
    step(MANUAL, 30);
    step(MANUAL, POST_ROLL + 1);
    TEST_ASSERT_EQUAL(0, starts);
    TEST_ASSERT_EQUAL(0, finishes);
}

void test_ar_plugin_control_alone_starts_nothing(void) {
    boot_manual();
    step(PLUGIN, 30);
    step(AUTO, 30); // plugin -> automatic: not a start from manual
    step(PLUGIN, 30);
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(0, starts);
}

void test_ar_return_to_manual_keeps_recording_for_the_post_roll(void) {
    start_session();
    step(AUTO, 60000);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, 30)); // not at once
    unsigned long t0 = now;
    while (now - t0 + 30 < POST_ROLL) TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, 30));
    TEST_ASSERT_TRUE(open);
    // The step that reaches the post-roll time finishes it.
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, POST_ROLL - (now - t0)));
    TEST_ASSERT_FALSE(open);
    TEST_ASSERT_EQUAL(1, finishes);
    // and nothing after that
    for (int i = 0; i < 100; i++) TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, 30000));
    TEST_ASSERT_EQUAL(1, finishes);
}

void test_ar_post_roll_ends_one_step_late_not_early(void) {
    start_session();
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));
}

void test_ar_automatic_again_in_the_post_roll_continues_the_same_recording(void) {
    start_session();
    step(MANUAL, 30);
    step(MANUAL, 100000);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30)); // no second start
    TEST_ASSERT_TRUE(open);
    // The old post-roll does not run out under the continued session.
    for (int i = 0; i < 20; i++) TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30000));
    TEST_ASSERT_EQUAL(1, starts);
    TEST_ASSERT_EQUAL(0, finishes);
    // The next return to manual gets a full post-roll of its own.
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));
    TEST_ASSERT_EQUAL(1, starts);
    TEST_ASSERT_EQUAL(1, finishes);
}

void test_ar_session_moving_to_plugin_control_keeps_its_recording(void) {
    start_session();
    step(PLUGIN, 30);
    step(PLUGIN, 10 * POST_ROLL); // no post-roll while the session is under plugin control
    step(AUTO, 30);
    step(PLUGIN, 30);
    TEST_ASSERT_TRUE(open);
    TEST_ASSERT_EQUAL(0, finishes);
    // Post-roll from the return to manual.
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));
}

void test_ar_plugin_control_in_the_post_roll_neither_ends_nor_extends_it(void) {
    start_session();
    step(MANUAL, 30);
    unsigned long t0 = now;
    step(PLUGIN, 60000); // a plugin takes control for a while
    TEST_ASSERT_TRUE(open);
    step(MANUAL, 30000); // and returns it: the post-roll is not restarted
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - (now - t0) - 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));

    // It also runs out while a plugin still holds control,
    start_session();
    step(MANUAL, 30);
    step(PLUGIN, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(PLUGIN, POST_ROLL));
    // and plugin -> automatic after that starts nothing (not a start from manual).
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30));
    TEST_ASSERT_EQUAL(1, starts);
}

void test_ar_automatic_from_plugin_in_the_post_roll_continues_the_recording(void) {
    start_session();
    step(MANUAL, 30);
    step(PLUGIN, 30);
    step(AUTO, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 2 * POST_ROLL));
    TEST_ASSERT_TRUE(open);
    TEST_ASSERT_EQUAL(1, starts);
}

void test_ar_stop_by_hand_in_the_session_wins(void) {
    start_session();
    close_by_hand();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30));
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, 30));
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_EQUAL(1, starts); // not restarted in the same session
    TEST_ASSERT_EQUAL(0, finishes);
    // The next session records again.
    TEST_ASSERT_EQUAL(AUTO_RECORD_START, step(AUTO, 30));
}

void test_ar_stop_by_hand_in_the_post_roll_wins(void) {
    start_session();
    step(MANUAL, 30);
    step(MANUAL, 60000);
    close_by_hand();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL));
    TEST_ASSERT_EQUAL(0, finishes);
    // Automatic again: a new session and a new recording, not the old one continued.
    TEST_ASSERT_EQUAL(AUTO_RECORD_START, step(AUTO, 30));
    TEST_ASSERT_EQUAL(2, starts);
}

void test_ar_recording_by_hand_is_left_alone(void) {
    boot_manual();
    start_by_hand();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30)); // already recording: no start
    step(AUTO, 60000);
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_TRUE(open); // never finished here
    TEST_ASSERT_EQUAL(0, starts);
    TEST_ASSERT_EQUAL(0, finishes);
}

void test_ar_restart_by_hand_makes_it_a_recording_by_hand(void) {
    // Within one control step the user stops the automatic recording and starts their own.
    start_session();
    start_by_hand();
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_TRUE(open);

    // The same during a post-roll.
    start_session();
    step(MANUAL, 30);
    start_by_hand();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_TRUE(open);
    TEST_ASSERT_EQUAL(0, finishes);
}

void test_ar_failed_start_is_tried_once_per_session(void) {
    boot_manual();
    sd_ok = false; // no SD card
    TEST_ASSERT_EQUAL(AUTO_RECORD_START, step(AUTO, 30));
    for (int i = 0; i < 100; i++) TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30));
    TEST_ASSERT_EQUAL(1, starts);
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_EQUAL(0, finishes);
    // Tried again at the next session.
    TEST_ASSERT_EQUAL(AUTO_RECORD_START, step(AUTO, 30));
}

void test_ar_recording_lost_to_an_error_is_not_finished_later(void) {
    // SD error in the session: the logger closes the recording.
    start_session();
    close_by_hand();
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    // SD error in the post-roll.
    start_session();
    step(MANUAL, 30);
    close_by_hand();
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_EQUAL(0, finishes);
}

void test_ar_close_that_was_not_reported_cannot_finish_a_later_recording(void) {
    start_session();
    step(MANUAL, 30);
    open = false; // closed without auto_record_closed()
    step(MANUAL, 30);
    open = true; // a recording by hand
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL + 1));
    TEST_ASSERT_TRUE(open);
}

void test_ar_setting_turned_off_in_the_session_still_gives_the_post_roll(void) {
    start_session();
    enabled = false;
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(AUTO, 30)); // and no new one
}

void test_ar_clock_wrap_in_the_post_roll(void) {
    start_session();
    now = ULONG_MAX - 1000; // the millisecond clock wraps during the post-roll
    step(MANUAL, 30);
    TEST_ASSERT_EQUAL(AUTO_RECORD_NOTHING, step(MANUAL, POST_ROLL - 1));
    TEST_ASSERT_TRUE(now < 1000000UL); // wrapped
    TEST_ASSERT_EQUAL(AUTO_RECORD_FINISH, step(MANUAL, 1));
}

void test_ar_post_roll_is_three_minutes(void) {
    TEST_ASSERT_EQUAL_UINT32(180000UL, AUTO_RECORD_POST_ROLL_MS);
}
