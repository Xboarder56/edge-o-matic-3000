#ifndef __calibration_h
#define __calibration_h

#ifdef __cplusplus
extern "C" {
#endif

#include "util/calibrate.h"
#include <stdbool.h>

/**
 * Calibration and rig check, device side: feeds the measuring steps (util/calibrate.h) with the
 * pressure readings of the control step, and owns the motor during the optional motor check.
 * The page (src/pages/calibrate.c) shows it and passes on the buttons.
 *
 * Everything here runs on the main task, except calibration_get_summary().
 *
 * Motor rules:
 * - The motor is switched on in one place only: calibration_answer_motor(true), which the page
 *   calls for a press of OK on the motor check screen, and only in manual mode with the motor
 *   at 0.
 * - It is switched off again by calibration_tick(), which the main loop calls on every pass
 *   whatever the screen shows: after CALIBRATE_MOTOR_MS, or at once when the mode is no longer
 *   manual, the speed is no longer the one set here, an update starts, or the controls are
 *   locked (a locked screen would ignore the STOP buttons).
 * - Every function here ends by switching the motor off if the motor check is no longer the
 *   current step, so no way out of that step (button, time, error, the page closing) leaves it
 *   on.
 */

/** The page opened: show the first screen. Nothing is measured yet. */
void calibration_open(void);

/** The page closed, or the user backed out: stop everything. */
void calibration_close(void);

/** Why a calibration cannot run now, or CALIBRATE_FAIL_NONE. */
calibrate_failure_t calibration_blocked(void);

/** Start measuring (the user pressed OK on the first screen). On failure the phase is FAILED. */
void calibration_begin(void);

/** Motor check screen: run it (OK) or skip it. */
void calibration_answer_motor(bool run);

/** Stop the motor check now and go on to the result. */
void calibration_stop_motor(void);

/**
 * @brief Result screen, OK: make the suggested limit the Arousal Limit and save the settings.
 * @return false if there is no result to apply, or the screen has only just appeared.
 */
bool calibration_apply(void);

/** Call on every pass of the main loop. Costs one comparison when no calibration is open. */
void calibration_tick(void);

/** The state, for the page. */
const calibrate_t* calibration_state(void);

/** Speed of the motor check (motor_max_speed). */
uint8_t calibration_motor_speed(void);

/**
 * The orgasm detector's state at the end of the rest step (orgasm_detect_state_t), or -1. After
 * eight seconds at rest it should be idle; anything else means its baseline is stuck.
 */
int calibration_detector_at_rest(void);

/** The last completed calibration since power-on, for getState. Safe from any task. */
typedef struct {
    int rest;
    int noise;
    int squeeze;
    int pickup; // noise with the motor running, -1 if the motor check was not run
    int suggested;
    bool applied;
} calibration_summary_t;

bool calibration_get_summary(calibration_summary_t* out);

#ifdef __cplusplus
}
#endif

#endif
