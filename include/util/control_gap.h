#ifndef __util__control_gap_h
#define __util__control_gap_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * The longest gap between two control steps (getState controlGapMaxMs): fed the time of the last
 * control sample on every pass of the main loop, it notes when that time moves on. Nothing is
 * measured before the first step, so the start-up does not count. No device dependencies, for
 * the native tests; src/system/diagnostics.c holds the device's one and its lock.
 */
typedef struct {
    bool started;
    uint32_t last_ms;    // time of the last step seen
    uint32_t max_gap_ms; // longest gap since the start or the last reset
    uint32_t max_at_ms;  // time of the step that ended it; 0 if none yet
} control_gap_t;

#define CONTROL_GAP_INIT { false, 0, 0, 0 }

/**
 * `sample_ms`: the time of the last control step (orgasm_control_get_last_update_ms(), 0 before
 * the first). A time equal to the last one seen is no step. Wraps of the 32-bit time are taken.
 * @return true if this was a new longest gap.
 */
bool control_gap_step(control_gap_t* gap, uint32_t sample_ms);

/** Forget the longest gap; the next one is measured from the last step seen. */
void control_gap_reset(control_gap_t* gap);

#ifdef __cplusplus
}
#endif

#endif
