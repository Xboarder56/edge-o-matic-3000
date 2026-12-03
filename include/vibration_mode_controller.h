#ifndef __VibrationModeController_h
#define __VibrationModeController_h

#include "config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vibration_pattern_step {
    int motor_speed;
    float hold_ticks;
    bool ramp_to;
} vibration_pattern_step_t;

typedef struct vibration_pattern {
    size_t step_count;
    vibration_pattern_step_t steps[];
} vibration_pattern_t;

typedef float (*vibration_mode_callback_t)(void);
typedef void (*vibration_mode_tick_func_t)(float motor_speed, uint16_t arousal);

typedef struct vibration_mode_controller {
    vibration_mode_callback_t start;
    vibration_mode_callback_t increment;
    vibration_mode_callback_t stop;
    vibration_mode_callback_t on_edge;
    vibration_mode_tick_func_t tick;
} vibration_mode_controller_t;

// Helper Functions

// Returns the increment for the current control tick of a given span.
//
// time_s keeps the unit it has always had: the span takes time_s x 50 control ticks of the
// releases up to 2.1.0, which is about time_s x 1.4 seconds (50 x OC_LEGACY_TICK_S). The step is
// scaled by the measured tick length, so that duration no longer depends on the tick rate.
//   increment_per_old_tick = (target - start) / (time_s * 50)
//   increment_this_tick = increment_per_old_tick * (seconds_in_this_tick / OC_LEGACY_TICK_S)
#include "orgasm_control.h"

#define OC_LEGACY_TICKS_PER_SETTING_SECOND 50.0f

#define calculate_increment(start, target, time_s)                                                 \
    ((time_s > 0)                                                                                  \
         ? ((float)(target - start) / ((float)time_s * OC_LEGACY_TICKS_PER_SETTING_SECOND)) *      \
               (orgasm_control_get_tick_seconds() / OC_LEGACY_TICK_S)                              \
         : 0)

// Vibration Modes
extern const vibration_mode_controller_t RampStopController;
extern const vibration_mode_controller_t EnhancementController;
extern const vibration_mode_controller_t DepletionController;
extern const vibration_mode_controller_t PatternController;

// Vibration Patterns
extern const vibration_pattern_t StepPattern;
extern const vibration_pattern_t WavePattern;

#ifdef __cplusplus
}
#endif

#endif