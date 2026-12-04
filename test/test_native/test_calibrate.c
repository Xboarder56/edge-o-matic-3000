/**
 * Calibration and rig check: the measuring steps and the arithmetic (src/util/calibrate.c).
 * The tests play the device side: they feed readings at the control-step rate and, like
 * src/calibration.c, run a pretend motor from calibrate_wants_motor().
 */
#include "../../src/util/calibrate.c"

#include <unity.h>

#define STEP_MS 28 // one control step
#define REST 2870
#define PRESSURE_MAX 4095

static calibrate_t cal;
static uint16_t buffer[CALIBRATE_SAMPLE_MAX];
static unsigned long now;
static calibrate_params_t params;
static unsigned rng;

// What the device side does with the motor: follow calibrate_wants_motor() after every call.
static bool motor_on;
static unsigned long motor_on_since, motor_longest_ms;
static int motor_starts;

static void follow_motor(void) {
    bool wants = calibrate_wants_motor(&cal);
    if (wants && !motor_on) {
        motor_on_since = now;
        motor_starts++;
    }
    if (!wants && motor_on && now - motor_on_since > motor_longest_ms) {
        motor_longest_ms = now - motor_on_since;
    }
    motor_on = wants;
}

static void reset(void) {
    now = 100000;
    rng = 12345;
    params = (calibrate_params_t){ .limit_percent = 100, .fixed_gate = 0, .pressure_max = PRESSURE_MAX };
    motor_on = false;
    motor_longest_ms = 0;
    motor_starts = 0;
    calibrate_open(&cal);
}

// -amplitude..+amplitude, the same sequence every run
static int noise(int amplitude) {
    if (amplitude == 0) return 0;
    rng = rng * 1103515245u + 12345u;
    return (int)((rng >> 16) % (unsigned)(2 * amplitude + 1)) - amplitude;
}

static void reading(int pressure) {
    now += STEP_MS;
    calibrate_step(&cal, now, true, (uint16_t)pressure);
    follow_motor();
}

// `ms` of steady pressure with noise, stopping early if the phase changes
static void hold(int pressure, int amplitude, unsigned long ms) {
    calibrate_phase_t phase = cal.phase;
    for (unsigned long t = 0; t < ms && cal.phase == phase; t += STEP_MS) {
        reading(pressure + noise(amplitude));
    }
}

// One squeeze of `height` above REST: up in 0.2 s, held 0.3 s, down in 0.3 s
static void squeeze(int height) {
    for (int i = 1; i <= 7; i++) reading(REST + height * i / 7);
    for (int i = 0; i < 11; i++) reading(REST + height);
    for (int i = 10; i >= 0; i--) reading(REST + height * i / 11);
}

static void begin(void) {
    TEST_ASSERT_TRUE(calibrate_begin(&cal, &params, buffer, CALIBRATE_SAMPLE_MAX, now));
    follow_motor();
}

// READY -> MOTOR_ASK with three squeezes of the given heights
static void measure(int amplitude, int h1, int h2, int h3) {
    begin();
    hold(REST, amplitude, CALIBRATE_REST_MS + 1000);
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
    hold(REST, amplitude, 1000);
    squeeze(h1);
    hold(REST, amplitude, 1500);
    squeeze(h2);
    hold(REST, amplitude, 1500);
    squeeze(h3);
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_ASK, cal.phase);
}

void test_cal_rest_gives_median_and_spread(void) {
    reset();
    begin();
    TEST_ASSERT_EQUAL(CALIBRATE_REST, cal.phase);
    hold(REST, 5, CALIBRATE_REST_MS + 1000);
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
    TEST_ASSERT_INT_WITHIN(1, REST, cal.rest);
    // Uniform noise of +-5: the 5th to 95th percentile spread is 9 or 10.
    TEST_ASSERT_INT_WITHIN(1, 9, cal.noise_rest);
    // A squeeze must rise four times the noise.
    TEST_ASSERT_EQUAL(4 * cal.noise_rest, cal.squeeze_rise);
}

void test_cal_rest_lasts_eight_seconds(void) {
    reset();
    begin();
    unsigned long t0 = now;
    while (cal.phase == CALIBRATE_REST) reading(REST);
    TEST_ASSERT_TRUE(now - t0 >= CALIBRATE_REST_MS);
    TEST_ASSERT_TRUE(now - t0 < CALIBRATE_REST_MS + 2 * STEP_MS);
}

void test_cal_rest_ignores_a_stray_reading(void) {
    reset();
    begin();
    for (unsigned long t = 0; t < CALIBRATE_REST_MS + 1000 && cal.phase == CALIBRATE_REST; t += STEP_MS) {
        // three wild readings among about 285
        reading((t / STEP_MS) % 100 == 50 ? 4000 : REST + noise(3));
    }
    TEST_ASSERT_INT_WITHIN(1, REST, cal.rest);
    TEST_ASSERT_TRUE(cal.noise_rest <= 7);
}

void test_cal_quiet_sensor_uses_the_smallest_rise(void) {
    reset();
    begin();
    hold(REST, 0, CALIBRATE_REST_MS + 1000);
    TEST_ASSERT_EQUAL(0, cal.noise_rest);
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE_MIN_RISE, cal.squeeze_rise);
}

void test_cal_no_readings_fails(void) {
    reset();
    begin();
    // The control loop is not running: time passes, no readings.
    for (int i = 0; i < 1000 && cal.phase == CALIBRATE_REST; i++) {
        now += 10;
        calibrate_step(&cal, now, false, 0);
    }
    TEST_ASSERT_EQUAL(CALIBRATE_FAILED, cal.phase);
    TEST_ASSERT_EQUAL(CALIBRATE_FAIL_NO_READINGS, cal.failure);
}

void test_cal_readings_faster_than_the_buffer_spacing(void) {
    // A 100 Hz control loop: one reading per 10 ms. The buffer takes one per 20 ms and must
    // still cover the whole rest step.
    reset();
    begin();
    unsigned long t0 = now;
    while (cal.phase == CALIBRATE_REST) {
        now += 10;
        // rest moves up by 40 counts in the second half
        calibrate_step(&cal, now, true, (uint16_t)(now - t0 < CALIBRATE_REST_MS / 2 ? REST : REST + 40));
    }
    TEST_ASSERT_TRUE(cal.sample_count <= CALIBRATE_SAMPLE_MAX);
    // Both halves are in the buffer: the spread sees the step.
    TEST_ASSERT_EQUAL(40, cal.noise_rest);
}

void test_cal_three_squeezes_give_the_median_height(void) {
    reset();
    measure(4, 300, 420, 340);
    TEST_ASSERT_EQUAL(3, cal.squeeze_count);
    TEST_ASSERT_INT_WITHIN(3, 300, cal.heights[0]);
    TEST_ASSERT_INT_WITHIN(3, 420, cal.heights[1]);
    TEST_ASSERT_INT_WITHIN(3, 340, cal.heights[2]);
    TEST_ASSERT_TRUE(calibrate_answer_motor(&cal, false, now));
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
    TEST_ASSERT_INT_WITHIN(3, 340, cal.result.squeeze);
    TEST_ASSERT_INT_WITHIN(3, 340, cal.result.suggested);
    TEST_ASSERT_INT_WITHIN(1, REST, cal.result.rest);
    TEST_ASSERT_EQUAL(-1, cal.result.noise_motor);
    TEST_ASSERT_EQUAL(cal.result.noise_rest, cal.result.noise);
    TEST_ASSERT_EQUAL(PRESSURE_MAX - cal.result.rest, cal.result.headroom);
}

void test_cal_small_ripple_is_not_a_squeeze(void) {
    reset();
    begin();
    hold(REST, 5, CALIBRATE_REST_MS + 1000);
    int need = cal.squeeze_rise;
    // Ripple just under the rise that starts a squeeze, for ten seconds.
    for (int i = 0; i < 350; i++) reading(REST + (i % 10 < 5 ? need - 2 : 0));
    TEST_ASSERT_EQUAL(0, cal.squeeze_count);
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
}

void test_cal_one_reading_spike_is_not_a_squeeze(void) {
    reset();
    begin();
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    hold(REST, 3, 500);
    reading(REST + 800); // one reading, 28 ms
    reading(REST);
    hold(REST, 3, 500);
    TEST_ASSERT_EQUAL(0, cal.squeeze_count);
    // A real one after it still counts.
    squeeze(300);
    TEST_ASSERT_EQUAL(1, cal.squeeze_count);
}

void test_cal_no_squeeze_times_out(void) {
    reset();
    begin();
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    unsigned long t0 = now;
    hold(REST, 3, 60000);
    TEST_ASSERT_EQUAL(CALIBRATE_FAILED, cal.phase);
    TEST_ASSERT_EQUAL(CALIBRATE_FAIL_NO_SQUEEZE, cal.failure);
    TEST_ASSERT_TRUE(now - t0 >= CALIBRATE_SQUEEZE_TIMEOUT_MS);
    TEST_ASSERT_TRUE(now - t0 < CALIBRATE_SQUEEZE_TIMEOUT_MS + 2 * STEP_MS);
}

void test_cal_each_squeeze_has_its_own_time(void) {
    reset();
    begin();
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    // 12 s of waiting before each squeeze: 36 s in all, each wait under the 15 s allowed.
    for (int i = 0; i < 3; i++) {
        hold(REST, 3, 12000);
        TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
        squeeze(300);
    }
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_ASK, cal.phase);
}

void test_cal_squeeze_held_too_long_fails(void) {
    reset();
    begin();
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    hold(REST + 400, 3, 60000); // squeezed and never let go
    TEST_ASSERT_EQUAL(CALIBRATE_FAILED, cal.phase);
    TEST_ASSERT_EQUAL(CALIBRATE_FAIL_NOT_RELEASED, cal.failure);
}

void test_cal_times_out_without_readings(void) {
    reset();
    begin();
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    for (int i = 0; i < 3000 && cal.phase == CALIBRATE_SQUEEZE; i++) {
        now += 10;
        calibrate_step(&cal, now, false, 0);
    }
    TEST_ASSERT_EQUAL(CALIBRATE_FAILED, cal.phase);
}

// ---- motor ----

void test_cal_motor_is_never_wanted_without_the_answer(void) {
    reset();
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));
    measure(4, 300, 300, 300);
    // Waiting on the motor screen for a minute: nothing starts by itself.
    for (int i = 0; i < 2000; i++) reading(REST + noise(4));
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_ASK, cal.phase);
    TEST_ASSERT_EQUAL(0, motor_starts);
}

void test_cal_motor_answer_is_refused_outside_its_screen(void) {
    reset();
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now)); // READY
    begin();
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now)); // REST
    hold(REST, 3, CALIBRATE_REST_MS + 1000);
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now)); // SQUEEZE
    follow_motor();
    TEST_ASSERT_EQUAL(0, motor_starts);
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
}

void test_cal_motor_answer_is_refused_just_after_the_screen_appears(void) {
    reset();
    measure(4, 300, 300, 300);
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now));
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now + CALIBRATE_INPUT_GUARD_MS - 1));
    follow_motor();
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_ASK, cal.phase);
    TEST_ASSERT_EQUAL(0, motor_starts);
    now += CALIBRATE_INPUT_GUARD_MS;
    TEST_ASSERT_TRUE(calibrate_answer_motor(&cal, true, now));
    follow_motor();
    TEST_ASSERT_EQUAL(1, motor_starts);
}

static void run_motor(void) {
    measure(4, 300, 300, 300);
    now += 2000;
    TEST_ASSERT_TRUE(calibrate_answer_motor(&cal, true, now));
    follow_motor();
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_RUN, cal.phase);
    TEST_ASSERT_TRUE(motor_on);
}

void test_cal_motor_runs_three_seconds_and_gives_its_noise(void) {
    reset();
    run_motor();
    unsigned long t0 = now;
    hold(REST, 20, 60000); // the motor shakes the sensor: +-20
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
    TEST_ASSERT_FALSE(motor_on);
    TEST_ASSERT_TRUE(now - t0 >= CALIBRATE_MOTOR_MS);
    TEST_ASSERT_TRUE(now - t0 < CALIBRATE_MOTOR_MS + 2 * STEP_MS);
    TEST_ASSERT_TRUE(motor_longest_ms < CALIBRATE_MOTOR_MS + 2 * STEP_MS);
    TEST_ASSERT_INT_WITHIN(4, 38, cal.result.noise_motor);
    TEST_ASSERT_EQUAL(cal.result.noise_motor, cal.result.noise);
    TEST_ASSERT_EQUAL(1, motor_starts);
}

void test_cal_motor_ends_by_time_without_readings(void) {
    reset();
    run_motor();
    unsigned long t0 = now;
    for (int i = 0; i < 10000 && cal.phase == CALIBRATE_MOTOR_RUN; i++) {
        now += 10;
        calibrate_step(&cal, now, false, 0);
        follow_motor();
    }
    TEST_ASSERT_FALSE(motor_on);
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
    TEST_ASSERT_TRUE(now - t0 <= CALIBRATE_MOTOR_MS + 10);
    TEST_ASSERT_EQUAL(-1, cal.result.noise_motor); // not measured
}

void test_cal_motor_run_up_is_left_out_of_the_noise(void) {
    reset();
    run_motor();
    unsigned long t0 = now;
    while (cal.phase == CALIBRATE_MOTOR_RUN) {
        // a jolt of 300 counts while the motor starts, quiet afterwards
        reading(now - t0 < CALIBRATE_MOTOR_SETTLE_MS - STEP_MS ? REST + 300 : REST + noise(2));
    }
    TEST_ASSERT_TRUE(cal.result.noise_motor <= 5);
}

void test_cal_motor_stop_goes_to_the_result_without_motor_noise(void) {
    reset();
    run_motor();
    hold(REST, 20, 1000);
    calibrate_stop_motor(&cal, now);
    follow_motor();
    TEST_ASSERT_FALSE(motor_on);
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
    TEST_ASSERT_EQUAL(-1, cal.result.noise_motor);
    TEST_ASSERT_TRUE(motor_longest_ms < 1200);
}

void test_cal_every_way_out_of_the_motor_check_stops_the_motor(void) {
    // by a failure reported from the device side (mode changed, update started...)
    reset();
    run_motor();
    calibrate_fail(&cal, CALIBRATE_FAIL_NOT_MANUAL);
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));
    TEST_ASSERT_EQUAL(CALIBRATE_FAILED, cal.phase);
    TEST_ASSERT_EQUAL(CALIBRATE_FAIL_NOT_MANUAL, cal.failure);

    // by the page closing
    reset();
    run_motor();
    calibrate_close(&cal);
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));
    TEST_ASSERT_EQUAL(CALIBRATE_OFF, cal.phase);

    // by the page opening again
    reset();
    run_motor();
    calibrate_open(&cal);
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));

    // and no later call brings it back
    calibrate_step(&cal, now + 100, true, REST);
    calibrate_stop_motor(&cal, now + 200);
    TEST_ASSERT_FALSE(calibrate_answer_motor(&cal, true, now + 5000));
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));
}

void test_cal_motor_is_wanted_in_no_other_phase(void) {
    reset();
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal)); // READY
    begin();
    for (int i = 0; i < 2000; i++) {
        // REST, SQUEEZE with squeezes, then the motor screen without an answer
        reading(REST + ((i / 40) % 3 == 1 && i > 320 ? 300 : 0));
        TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));
    }
    TEST_ASSERT_EQUAL(CALIBRATE_MOTOR_ASK, cal.phase);
    TEST_ASSERT_TRUE(calibrate_answer_motor(&cal, false, now)); // skip
    TEST_ASSERT_FALSE(calibrate_wants_motor(&cal));             // RESULT
    calibrate_fail(&cal, CALIBRATE_FAIL_MOTOR_ON);              // no effect in RESULT
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
}

// ---- result ----

static calibrate_result_t result(int percent, int fixed_gate, int rest, int n0, int nm, int s) {
    calibrate_params_t p = { .limit_percent = percent, .fixed_gate = fixed_gate, .pressure_max = PRESSURE_MAX };
    calibrate_result_t r;
    calibrate_compute_result(&r, &p, rest, n0, nm, s);
    return r;
}

void test_cal_suggested_limit_is_the_squeeze_times_the_percentage(void) {
    TEST_ASSERT_EQUAL(310, result(100, 0, 2870, 10, -1, 310).suggested);
    TEST_ASSERT_EQUAL(155, result(50, 0, 2870, 10, -1, 310).suggested);
    TEST_ASSERT_EQUAL(930, result(300, 0, 2870, 10, -1, 310).suggested);
    TEST_ASSERT_EQUAL(77, result(25, 0, 2870, 10, -1, 310).suggested);
}

void test_cal_suggested_limit_stays_in_the_menu_range(void) {
    TEST_ASSERT_EQUAL(10, result(100, 0, 2870, 0, -1, 4).suggested);
    TEST_ASSERT_EQUAL(10, result(25, 0, 2870, 0, -1, 30).suggested);
    TEST_ASSERT_EQUAL(2048, result(100, 0, 500, 0, -1, 3000).suggested);
    TEST_ASSERT_EQUAL(2048, result(300, 0, 500, 0, -1, 1200).suggested);
    TEST_ASSERT_EQUAL(2048, result(100, 0, 500, 0, -1, 2048).suggested);
    TEST_ASSERT_EQUAL(2047, result(100, 0, 500, 0, -1, 2047).suggested);
}

void test_cal_noise_is_the_larger_of_rest_and_motor(void) {
    TEST_ASSERT_EQUAL(12, result(100, 0, 2870, 12, -1, 300).noise);
    TEST_ASSERT_EQUAL(30, result(100, 0, 2870, 12, 30, 300).noise);
    TEST_ASSERT_EQUAL(12, result(100, 0, 2870, 12, 5, 300).noise);
}

void test_cal_warns_when_three_squeezes_do_not_fit_under_the_ceiling(void) {
    TEST_ASSERT_FALSE(result(100, 0, 2870, 10, -1, 400).near_ceiling); // 2870 + 1200 = 4070
    TEST_ASSERT_FALSE(result(100, 0, 2895, 10, -1, 400).near_ceiling); // 4095 exactly
    TEST_ASSERT_TRUE(result(100, 0, 2896, 10, -1, 400).near_ceiling);
    TEST_ASSERT_TRUE(result(100, 0, 3500, 10, -1, 400).near_ceiling);
    TEST_ASSERT_EQUAL(595, result(100, 0, 3500, 10, -1, 400).headroom);
}

void test_cal_warns_when_noise_is_over_half_the_gate(void) {
    // limit 300 -> gate 30 -> half is 15
    TEST_ASSERT_FALSE(result(100, 0, 2870, 15, -1, 300).noise_high);
    TEST_ASSERT_TRUE(result(100, 0, 2870, 16, -1, 300).noise_high);
    // the motor's noise counts
    TEST_ASSERT_TRUE(result(100, 0, 2870, 5, 16, 300).noise_high);
    // a fixed arousal_peak_min_amplitude replaces limit / 10
    TEST_ASSERT_FALSE(result(100, 60, 2870, 30, -1, 300).noise_high);
    TEST_ASSERT_TRUE(result(100, 60, 2870, 31, -1, 300).noise_high);
    // a lower percentage lowers the limit and with it the gate
    TEST_ASSERT_TRUE(result(50, 0, 2870, 10, -1, 300).noise_high); // limit 150, gate 15
}

void test_cal_apply_is_refused_just_after_the_result_appears(void) {
    reset();
    measure(4, 300, 300, 300);
    TEST_ASSERT_FALSE(calibrate_can_apply(&cal, now)); // not the result screen
    calibrate_answer_motor(&cal, false, now);
    TEST_ASSERT_EQUAL(CALIBRATE_RESULT, cal.phase);
    TEST_ASSERT_FALSE(calibrate_can_apply(&cal, now));
    TEST_ASSERT_FALSE(calibrate_can_apply(&cal, now + CALIBRATE_INPUT_GUARD_MS - 1));
    TEST_ASSERT_TRUE(calibrate_can_apply(&cal, now + CALIBRATE_INPUT_GUARD_MS));
}

void test_cal_begin_needs_the_first_screen_and_a_buffer(void) {
    reset();
    TEST_ASSERT_FALSE(calibrate_begin(&cal, &params, NULL, CALIBRATE_SAMPLE_MAX, now));
    TEST_ASSERT_EQUAL(CALIBRATE_READY, cal.phase);
    begin();
    TEST_ASSERT_FALSE(calibrate_begin(&cal, &params, buffer, CALIBRATE_SAMPLE_MAX, now)); // already running
    calibrate_close(&cal);
    TEST_ASSERT_FALSE(calibrate_begin(&cal, &params, buffer, CALIBRATE_SAMPLE_MAX, now)); // closed
}

void test_cal_remaining_time(void) {
    reset();
    TEST_ASSERT_EQUAL_UINT32(0, calibrate_remaining_ms(&cal, now));
    begin();
    TEST_ASSERT_EQUAL_UINT32(CALIBRATE_REST_MS, calibrate_remaining_ms(&cal, now));
    TEST_ASSERT_EQUAL_UINT32(CALIBRATE_REST_MS - 3000, calibrate_remaining_ms(&cal, now + 3000));
    TEST_ASSERT_EQUAL_UINT32(0, calibrate_remaining_ms(&cal, now + CALIBRATE_REST_MS + 500));
}

void test_cal_clock_wrap(void) {
    reset();
    now = (unsigned long)-3000L; // the millisecond clock wraps during the rest step
    begin();
    unsigned long steps = 0;
    while (cal.phase == CALIBRATE_REST && steps++ < 1000) reading(REST + noise(3));
    TEST_ASSERT_EQUAL(CALIBRATE_SQUEEZE, cal.phase);
    TEST_ASSERT_INT_WITHIN(2 * STEP_MS, CALIBRATE_REST_MS, steps * STEP_MS);
}
