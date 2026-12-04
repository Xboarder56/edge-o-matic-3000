#ifndef __util__calibrate_h
#define __util__calibrate_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Calibration and rig check: the measuring steps and the arithmetic, with no device
 * dependencies (native tests: test/test_native/test_calibrate.c). src/calibration.c feeds it the
 * pressure readings and owns the motor; src/pages/calibrate.c shows it.
 *
 *   READY      waiting for the user to start
 *   REST       CALIBRATE_REST_MS at rest: resting pressure (median) and noise (spread between
 *              the 5th and 95th percentile)
 *   SQUEEZE    CALIBRATE_SQUEEZES squeezes; each must come within
 *              CALIBRATE_SQUEEZE_TIMEOUT_MS. Squeeze size = median height above rest.
 *   MOTOR_ASK  waiting for the user: run the motor check, or skip it
 *   MOTOR_RUN  motor on for CALIBRATE_MOTOR_MS: noise with the motor running
 *   RESULT     the numbers and a suggested Arousal Limit
 *   FAILED     stopped, with the reason
 *
 * This code never touches the motor. calibrate_wants_motor() is true in MOTOR_RUN and in no
 * other phase; MOTOR_RUN is entered only by calibrate_answer_motor(run = true), and left after
 * CALIBRATE_MOTOR_MS at the latest, by time alone.
 */

#define CALIBRATE_REST_MS 8000UL
#define CALIBRATE_SQUEEZES 3
#define CALIBRATE_SQUEEZE_TIMEOUT_MS 15000UL
#define CALIBRATE_MOTOR_MS 3000UL
// The motor's run-up is left out of the noise measurement.
#define CALIBRATE_MOTOR_SETTLE_MS 500UL
// A rise shorter than this is a glitch, not a squeeze.
#define CALIBRATE_SQUEEZE_MIN_MS 100UL
// Smallest rise above rest that starts a squeeze (ADC counts); otherwise four times the noise.
#define CALIBRATE_SQUEEZE_MIN_RISE 15
// "Run the motor" and "apply" are refused for this long after their screen appears, so that a
// press meant for the screen before cannot start the motor or change the limit.
#define CALIBRATE_INPUT_GUARD_MS 700UL
// One stored reading per this many milliseconds at most; the buffer then covers the rest step.
#define CALIBRATE_SAMPLE_SPACING_MS 20UL
#define CALIBRATE_SAMPLE_MAX (CALIBRATE_REST_MS / CALIBRATE_SAMPLE_SPACING_MS)
// Fewer readings than this in a step is no measurement.
#define CALIBRATE_SAMPLE_MIN 20
// The suggested limit stays within what the menu and the knob allow.
#define CALIBRATE_LIMIT_MIN 10
#define CALIBRATE_LIMIT_MAX 2048
// Range of calibrate_limit_percent.
#define CALIBRATE_PERCENT_MIN 25
#define CALIBRATE_PERCENT_MAX 300

typedef enum {
    CALIBRATE_OFF = 0,
    CALIBRATE_READY,
    CALIBRATE_REST,
    CALIBRATE_SQUEEZE,
    CALIBRATE_MOTOR_ASK,
    CALIBRATE_MOTOR_RUN,
    CALIBRATE_RESULT,
    CALIBRATE_FAILED,
} calibrate_phase_t;

typedef enum {
    CALIBRATE_FAIL_NONE = 0,
    CALIBRATE_FAIL_NO_READINGS,
    CALIBRATE_FAIL_NO_SQUEEZE,
    CALIBRATE_FAIL_NOT_RELEASED,
    // Reported by the device side (src/calibration.c):
    CALIBRATE_FAIL_NOT_MANUAL,
    CALIBRATE_FAIL_MOTOR_ON,
    CALIBRATE_FAIL_UPDATING,
    CALIBRATE_FAIL_NO_MEMORY,
} calibrate_failure_t;

typedef struct {
    // Suggested limit as a percentage of the squeeze size (calibrate_limit_percent).
    int limit_percent;
    // arousal_peak_min_amplitude: smallest rise that counts, or 0 for a tenth of the limit.
    int fixed_gate;
    // Top of the sensor range (EOM_HAL_PRESSURE_MAX).
    int pressure_max;
} calibrate_params_t;

typedef struct {
    int rest;        // resting pressure
    int noise_rest;  // noise at rest
    int noise_motor; // noise with the motor running, or -1: not measured
    int noise;       // the larger of the two
    int squeeze;     // squeeze size: median height of the squeezes above rest
    int headroom;    // from rest to the top of the sensor range
    int suggested;   // suggested Arousal Limit
    // Three squeezes on top of the resting pressure do not fit in the sensor range.
    bool near_ceiling;
    // The noise is more than half of the smallest rise that would count at the suggested limit.
    bool noise_high;
} calibrate_result_t;

typedef struct {
    calibrate_phase_t phase;
    calibrate_failure_t failure;
    calibrate_params_t params;
    unsigned long phase_start_ms;

    // Readings of the current step (REST, MOTOR_RUN). The buffer belongs to the caller.
    uint16_t* samples;
    size_t sample_cap;
    size_t sample_count;
    unsigned long last_sample_ms;

    int rest;
    int noise_rest;
    int noise_motor;

    // Rise above rest that starts a squeeze; a squeeze ends at half of it.
    int squeeze_rise;
    int heights[CALIBRATE_SQUEEZES];
    int squeeze_count;
    bool in_squeeze;
    int peak;
    unsigned long squeeze_start_ms;
    // Start of the wait for the current squeeze.
    unsigned long wait_start_ms;
    // Latest reading above rest, for the display.
    int rise_now;

    calibrate_result_t result;
} calibrate_t;

/** Any phase -> READY. Forgets everything. */
void calibrate_open(calibrate_t* c);

/** Any phase -> OFF. */
void calibrate_close(calibrate_t* c);

/**
 * @brief READY -> REST.
 * @param buffer Room for `cap` readings (CALIBRATE_SAMPLE_MAX is enough), kept by the caller
 *               until the phase is RESULT, FAILED or OFF.
 * @return false if the phase is not READY or there is no buffer; nothing changes then.
 */
bool calibrate_begin(
    calibrate_t* c, const calibrate_params_t* params, uint16_t* buffer, size_t cap,
    unsigned long now_ms
);

/**
 * @brief Call often (every pass of the main loop). Steps that end by time end here, whether or
 *        not readings arrive.
 * @param has_reading `pressure` is a new reading (one per control step).
 */
void calibrate_step(calibrate_t* c, unsigned long now_ms, bool has_reading, uint16_t pressure);

/**
 * @brief The user's answer on the motor check screen. run = true is the only way into
 *        MOTOR_RUN.
 * @return false if it was not accepted: not in MOTOR_ASK, or run = true within
 *         CALIBRATE_INPUT_GUARD_MS of the screen appearing.
 */
bool calibrate_answer_motor(calibrate_t* c, bool run, unsigned long now_ms);

/** MOTOR_RUN -> RESULT now, without a motor noise figure. */
void calibrate_stop_motor(calibrate_t* c, unsigned long now_ms);

/** A measuring phase -> FAILED with this reason. No effect in OFF, RESULT or FAILED. */
void calibrate_fail(calibrate_t* c, calibrate_failure_t why);

/** True in MOTOR_RUN only. */
bool calibrate_wants_motor(const calibrate_t* c);

/** True in RESULT once CALIBRATE_INPUT_GUARD_MS have passed. */
bool calibrate_can_apply(const calibrate_t* c, unsigned long now_ms);

/** Milliseconds left of a timed step (REST, MOTOR_RUN, the wait for a squeeze), else 0. */
unsigned long calibrate_remaining_ms(const calibrate_t* c, unsigned long now_ms);

/** The result arithmetic by itself (also used by the tests). */
void calibrate_compute_result(
    calibrate_result_t* out, const calibrate_params_t* params, int rest, int noise_rest,
    int noise_motor, int squeeze
);

#ifdef __cplusplus
}
#endif

#endif
