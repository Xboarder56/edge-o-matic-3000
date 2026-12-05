#ifndef __orgasm_control_h
#define __orgasm_control_h

#ifdef __cplusplus
extern "C" {
#endif

#include "config.h"
#include "util/stop_latch.h"
#include "vibration_mode_controller.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// This enum has an associated strings array in orgasm_control.c
typedef enum orgasm_output_mode {
    OC_MANUAL_CONTROL,
    OC_AUTOMAITC_CONTROL,
    // A plugin has taken exclusive control of the motor (via
    // orgasm_control_request_plugin_control()); the built-in auto-edging
    // state machine stands down entirely and motor_speed is driven only by
    // orgasm_control_set_motor_speed_direct().
    OC_PLUGIN_CONTROL,
    _OC_MODE_MAX,
    _OC_MODE_ERROR = -1
} orgasm_output_mode_t;

typedef enum oc_bool {
    ocFALSE,
    ocTRUE,
} oc_bool_t;

void orgasm_control_init(void);
void orgasm_control_tick(void);

// Fetch Data
uint16_t orgasm_control_get_arousal(void);
float orgasm_control_get_arousal_percent(void);
/**
 * Mean length of one control tick, in seconds, as measured on a device running 2.1.0. Up to that
 * release the decay, the motor ramp, the detector baseline and the clench boost advanced by a fixed
 * step per tick. They now advance by (real time / OC_LEGACY_TICK_S) steps, so a saved setting
 * behaves as it did while no longer depending on how often the tick happens to run.
 */
#ifndef OC_LEGACY_TICK_S
#define OC_LEGACY_TICK_S 0.0284f
#endif
/** Seconds the current control tick stands for (0 on the first tick, capped after a stall). */
float orgasm_control_get_tick_seconds(void);
uint8_t orgasm_control_get_motor_speed(void);
float orgasm_control_get_motor_speed_percent(void);
uint16_t orgasm_control_get_last_pressure(void);
uint16_t orgasm_control_get_average_pressure(void);
oc_bool_t orgasm_control_updated(void);
// esp_timer ms of the last control-loop sample; changes once per tick.
unsigned long orgasm_control_get_last_update_ms(void);

/**
 * What the control loop published at the end of its latest sample, for the WebSocket readings
 * frame. All fields belong to the same sample: the control loop stores them together and this
 * copies them together (a short critical section on both sides), so it can be called from any
 * task.
 */
typedef struct {
    // Control samples taken since power-on; 0 before the first. Goes up by one per sample, so a
    // reader that sees it jump by more has missed samples.
    uint32_t seq;
    // Time of that sample: orgasm_control_get_last_update_ms(). Recording rows are timed by it.
    unsigned long sample_ms;
    // The limit arousal was compared with (sensitivity_threshold plus a plugin's offset): the
    // sensitivity_threshold column of a recording.
    int threshold;
    // The low point squeezes are measured from: the lowest pressure since the last squeeze that
    // counted. A squeeze adds its height above this to arousal.
    uint16_t trough;
    // "running" (motor on, watching the limit), "cooldown" (motor stopped after a denial) or
    // "resuming" (motor restarted, hold-off running). Only automatic mode moves it; in manual
    // and plugin mode it keeps its last value.
    const char* ctl;
    // Milliseconds of cooldown left at that sample, the random extra time included. 0 unless
    // in automatic mode and in cooldown. A squeeze during the cooldown starts it again.
    uint32_t ctl_left_ms;
} orgasm_control_sample_info_t;

void orgasm_control_get_sample_info(orgasm_control_sample_info_t* info);

/**
 * Why the control loop is denying, for handlers of EVT_ORGASM_DENIAL: "limit" (arousal went over
 * the limit) or "earlyStop" (arousal_early_stop: only the squeeze still rising would take it
 * over). NULL except while the control loop is dispatching that event.
 */
const char* orgasm_control_get_denial_reason(void);

void orgasm_control_clear_update_flag(void);
// Highest Arousal Limit the settings menu, the main-screen knob and the plugin "adjust" action
// reach. A higher value can still be set in the config file, over the API or by a plugin "set".
#define OC_AROUSAL_LIMIT_MENU_MAX 2048
// Change the Arousal Limit by a step (knob, plugin action). Raising stops at
// OC_AROUSAL_LIMIT_MENU_MAX, or at the current value if that is already higher.
void orgasm_control_increment_arousal_threshold(int threshold);
void orgasm_control_set_arousal_threshold(int threshold);
int orgasm_control_get_arousal_threshold(void);
/** Threshold used for edging decisions: the saved setting plus the session offset, minimum 10. */
int orgasm_control_get_effective_threshold(void);
/** Session-only threshold offset (negative = more sensitive). Never saved; cleared on manual. */
void orgasm_control_set_threshold_offset(int offset);
int orgasm_control_get_threshold_offset(void);
/**
 * Switch to automatic edging (the plugin action). Returns false if refused: a firmware update is
 * in progress, or the user stop is latched.
 */
bool orgasm_control_start_automatic_control(void);

// Set Controls
void orgasm_control_control_motor(orgasm_output_mode_t control);
void orgasm_control_set_motor_speed(uint8_t speed);

void orgasm_control_pause_control(void);
void orgasm_control_resume_control(void);

orgasm_output_mode_t orgasm_control_get_output_mode(void);
void orgasm_control_set_output_mode(orgasm_output_mode_t mode);
/** Set the knob LED to the colour of the current mode again, after something else has used it. */
void orgasm_control_refresh_led(void);
const char* orgasm_control_get_output_mode_str(void);
orgasm_output_mode_t orgasm_control_str_to_output_mode(const char* str);

// Plugin motor control (backs the mt-actions motor:* host functions)
/** False, and nothing changes, while the user stop is latched. */
bool orgasm_control_request_plugin_control(void);
void orgasm_control_release_plugin_control(void);
oc_bool_t orgasm_control_is_plugin_control(void);
/** False, and nothing changes, while the user stop is latched. */
bool orgasm_control_set_motor_speed_direct(uint8_t speed);

/**
 * The user stop (WebSocket "stop"). Any task; never waits on anything. Latches, then sets manual
 * mode and writes motor 0 at once; the control task finishes it at its next pass (vibration mode
 * stopped, accessories and plugins told). While latched, every control step writes motor 0 and
 * plugins cannot take motor control, start automatic mode or set a speed. Not saved: a restart
 * starts unlatched. doc/WebSocket.md, "stop".
 */
void orgasm_control_stop(void);
bool orgasm_control_stop_latched(void);
/**
 * A plugin asks for motor control, automatic mode or a speed (`what` names the call, for the
 * log): false while the stop is latched. Only the first refusal after a stop is logged.
 */
bool orgasm_control_plugin_allowed(const char* what);
/** Stops since power-on; changes with each stop. */
uint32_t orgasm_control_stop_count(void);
/**
 * A user action, which clears the stop latch if stop_latch_input_clears() says so. Call it before
 * carrying the action out. Any task.
 */
void orgasm_control_user_input(stop_input_t input, int value);

/// @deprecated Use data_logger_start_recording() from data_logger.h instead.
__attribute__((deprecated("Use data_logger_start_recording() instead"))) void
orgasm_control_start_recording(void);

/// @deprecated Use data_logger_stop_recording() from data_logger.h instead.
__attribute__((deprecated("Use data_logger_stop_recording() instead"))) void
orgasm_control_stop_recording(void);

/// @deprecated Use data_logger_is_recording() from data_logger.h instead.
__attribute__((deprecated("Use data_logger_is_recording() instead"))) oc_bool_t
orgasm_control_is_recording(void);

#ifdef __cplusplus
}
#endif

#endif
