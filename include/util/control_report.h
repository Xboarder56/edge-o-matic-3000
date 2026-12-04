#ifndef __util__control_report_h
#define __util__control_report_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/**
 * How the control loop's state is reported to WebSocket clients (readings "ctl" and
 * "ctlLeftMs", the denial event's "reason"). Kept apart from orgasm_control.c so that the native
 * tests cover it. Nothing here takes part in the control decisions.
 */

/** Why arousal counts as over the limit, in the order the control loop tests it. */
typedef enum {
    CONTROL_OVER_NONE = 0,
    CONTROL_OVER_LIMIT,      // arousal is above the limit
    CONTROL_OVER_EARLY_STOP, // arousal_early_stop: only the squeeze still rising takes it over
} control_over_t;

/** "limit" or "earlyStop"; NULL for CONTROL_OVER_NONE. */
const char* control_over_name(control_over_t over);

/**
 * "running", "cooldown" or "resuming" for the control loop's states 0, 1 and 2 (the order of
 * oc_control_state_t in orgasm_control.c). Anything else is the state the loop recovers to,
 * "resuming".
 */
const char* control_state_name(int state);

/**
 * Milliseconds of cooldown left at `now_ms`: the cooldown started at `start_ms` and lasts
 * `delay_ms` plus `jitter_ms`. 0 once it is over, never more than its whole length (the control
 * loop reads its clock a moment after the sample's time, so a cooldown restarted in this sample
 * starts a millisecond in the future). A negative delay counts as none. The clock values are the
 * 32-bit millisecond counters the control loop keeps, which wrap around after 49 days.
 */
uint32_t control_cooldown_left_ms(
    unsigned long start_ms, long delay_ms, unsigned long jitter_ms, unsigned long now_ms
);

#ifdef __cplusplus
}
#endif

#endif
