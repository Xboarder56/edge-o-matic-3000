#ifndef __orgasm_control_h
#define __orgasm_control_h

#ifdef __cplusplus
extern "C" {
#endif

#include "config.h"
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
/** Switch to automatic edging. Returns false if refused (firmware update in progress). */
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
void orgasm_control_request_plugin_control(void);
void orgasm_control_release_plugin_control(void);
oc_bool_t orgasm_control_is_plugin_control(void);
void orgasm_control_set_motor_speed_direct(uint8_t speed);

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
