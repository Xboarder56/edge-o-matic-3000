#include "calibration.h"
#include "config.h"
#include "eom-hal.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "orgasm_control.h"
#include "orgasm_detection.h"
#include "ui/control_lock.h"
#include "ui/ui.h"
#include "update_mode.h"
#include <stdlib.h>

static const char* TAG = "calibration";

static calibrate_t cal;
static uint16_t* buffer;

// The motor is running because the motor check switched it on, at this speed.
static bool motor_ours;
static uint8_t motor_speed;

static unsigned long last_reading_ms;
static int detector_at_rest = -1;
static bool result_reported;

static portMUX_TYPE summary_lock = portMUX_INITIALIZER_UNLOCKED;
static calibration_summary_t summary;
static bool summary_valid;

static unsigned long now_ms(void) {
    return (unsigned long)(esp_timer_get_time() / 1000);
}

static bool measuring(calibrate_phase_t phase) {
    return phase == CALIBRATE_REST || phase == CALIBRATE_SQUEEZE ||
           phase == CALIBRATE_MOTOR_ASK || phase == CALIBRATE_MOTOR_RUN;
}

static void report_result(void) {
    const calibrate_result_t* r = &cal.result;
    ESP_LOGI(
        TAG,
        "Calibration: rest %d, noise %d (rest %d, motor %d), squeeze %d, headroom %d, "
        "suggested limit %d (current %d)%s%s",
        r->rest, r->noise, r->noise_rest, r->noise_motor, r->squeeze, r->headroom, r->suggested,
        Config.sensitivity_threshold, r->near_ceiling ? ", sensor near its ceiling" : "",
        r->noise_high ? ", noise high for this limit" : ""
    );

    portENTER_CRITICAL(&summary_lock);
    summary.rest = r->rest;
    summary.noise = r->noise;
    summary.squeeze = r->squeeze;
    summary.pickup = r->noise_motor;
    summary.suggested = r->suggested;
    summary.applied = false;
    summary_valid = true;
    portEXIT_CRITICAL(&summary_lock);
}

/**
 * Runs at the end of every function that can change the phase. The motor rule lives here: if the
 * motor check switched the motor on and the motor check is no longer the current step, the motor
 * goes off, whatever ended the step.
 */
static void settle(void) {
    if (motor_ours && !calibrate_wants_motor(&cal)) {
        motor_ours = false;
        // Also clears the speed that plugin control would otherwise take over and keep.
        orgasm_control_set_motor_speed(0);
    }

    if (buffer != NULL && !measuring(cal.phase)) {
        cal.samples = NULL;
        cal.sample_cap = 0;
        cal.sample_count = 0;
        free(buffer);
        buffer = NULL;
    }

    if (cal.phase == CALIBRATE_RESULT && !result_reported) {
        result_reported = true;
        report_result();
    }
}

calibrate_failure_t calibration_blocked(void) {
    if (update_mode_active()) return CALIBRATE_FAIL_UPDATING;
    if (orgasm_control_get_output_mode() != OC_MANUAL_CONTROL) return CALIBRATE_FAIL_NOT_MANUAL;
    // During the motor check the motor must be at the speed set here; a different speed means
    // something else has taken it. At every other time it must be off.
    uint8_t expected = motor_ours ? motor_speed : 0;
    if (eom_hal_get_motor_speed() != expected) return CALIBRATE_FAIL_MOTOR_ON;
    return CALIBRATE_FAIL_NONE;
}

void calibration_open(void) {
    calibrate_open(&cal);
    detector_at_rest = -1;
    result_reported = false;
    settle();
}

void calibration_close(void) {
    calibrate_close(&cal);
    settle();
}

void calibration_begin(void) {
    if (cal.phase != CALIBRATE_READY) return;

    calibrate_failure_t why = calibration_blocked();
    if (why == CALIBRATE_FAIL_NONE && buffer == NULL) {
        buffer = malloc(CALIBRATE_SAMPLE_MAX * sizeof(buffer[0]));
        if (buffer == NULL) why = CALIBRATE_FAIL_NO_MEMORY;
    }

    if (why != CALIBRATE_FAIL_NONE) {
        calibrate_fail(&cal, why);
    } else {
        // Read once and bounded here: another task can store a setting before it is checked.
        int percent = Config.calibrate_limit_percent;
        if (percent < CALIBRATE_PERCENT_MIN) percent = CALIBRATE_PERCENT_MIN;
        if (percent > CALIBRATE_PERCENT_MAX) percent = CALIBRATE_PERCENT_MAX;
        calibrate_params_t params = {
            .limit_percent = percent,
            .fixed_gate = Config.arousal_peak_min_amplitude,
            .pressure_max = EOM_HAL_PRESSURE_MAX,
        };
        last_reading_ms = orgasm_control_get_last_update_ms();
        calibrate_begin(&cal, &params, buffer, CALIBRATE_SAMPLE_MAX, now_ms());
    }
    settle();
}

void calibration_answer_motor(bool run) {
    if (cal.phase != CALIBRATE_MOTOR_ASK) return;

    if (!run) {
        calibrate_answer_motor(&cal, false, now_ms());
    } else {
        uint8_t speed = Config.motor_max_speed;
        calibrate_failure_t why = calibration_blocked();
        if (why != CALIBRATE_FAIL_NONE) {
            calibrate_fail(&cal, why);
        } else if (speed == 0) {
            // Nothing to run: go on as if skipped.
            calibrate_answer_motor(&cal, false, now_ms());
        } else if (calibrate_answer_motor(&cal, true, now_ms())) {
            motor_ours = true;
            motor_speed = speed;
            orgasm_control_set_motor_speed(speed);
            ESP_LOGI(TAG, "Motor check: speed %d for %lu ms", speed, CALIBRATE_MOTOR_MS);
        }
    }
    settle();
}

void calibration_stop_motor(void) {
    calibrate_stop_motor(&cal, now_ms());
    settle();
}

bool calibration_apply(void) {
    if (!calibrate_can_apply(&cal, now_ms())) return false;

    int limit = cal.result.suggested;
    ESP_LOGI(
        TAG, "Calibration applied: Arousal Limit %d -> %d", Config.sensitivity_threshold, limit
    );
    // Stores the value and saves the settings, as turning the knob on the main screen does.
    orgasm_control_set_arousal_threshold(limit);

    portENTER_CRITICAL(&summary_lock);
    summary.applied = true;
    portEXIT_CRITICAL(&summary_lock);
    return true;
}

void calibration_tick(void) {
    calibrate_phase_t phase = cal.phase;
    if (phase == CALIBRATE_OFF) return;

    if (phase == CALIBRATE_MOTOR_RUN && control_lock_is_locked()) {
        // A locked screen ignores the buttons, STOP included, so the motor check cannot be left
        // running under a lock (from a plugin or the API). End it as a button stop does.
        ESP_LOGW(TAG, "Controls locked: motor check stopped");
        calibrate_stop_motor(&cal, now_ms());
    } else if (measuring(phase)) {
        calibrate_failure_t why = calibration_blocked();
        if (why != CALIBRATE_FAIL_NONE) {
            ESP_LOGW(TAG, "Calibration stopped in phase %d: reason %d", phase, why);
            calibrate_fail(&cal, why);
        } else {
            // One reading per control step, and the same one that arousal is worked out from.
            unsigned long reading_ms = orgasm_control_get_last_update_ms();
            bool fresh = reading_ms != last_reading_ms;
            last_reading_ms = reading_ms;
            uint16_t pressure = Config.use_average_values ? orgasm_control_get_average_pressure()
                                                          : orgasm_control_get_last_pressure();
            calibrate_step(&cal, now_ms(), fresh, pressure);

            if (phase == CALIBRATE_REST && cal.phase != CALIBRATE_REST) {
                detector_at_rest = (int)orgasm_detection_get_state();
            }
            // The steps that run by themselves keep the screen on: the user is reading it and
            // not pressing anything.
            if (phase != CALIBRATE_MOTOR_ASK) ui_reset_idle_timer();
        }
    }
    settle();
}

const calibrate_t* calibration_state(void) {
    return &cal;
}

uint8_t calibration_motor_speed(void) {
    return motor_ours ? motor_speed : Config.motor_max_speed;
}

int calibration_detector_at_rest(void) {
    return detector_at_rest;
}

bool calibration_get_summary(calibration_summary_t* out) {
    portENTER_CRITICAL(&summary_lock);
    bool valid = summary_valid;
    if (valid) *out = summary;
    portEXIT_CRITICAL(&summary_lock);
    return valid;
}
