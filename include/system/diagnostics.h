#ifndef __system__diagnostics_h
#define __system__diagnostics_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * Health figures for getState. Every read here is cheap: no card or bus access, no lock held for
 * longer than a few instructions, and nothing the control loop waits for.
 */

/** esp_reset_reason() as a name: "poweron", "panic", "task_wdt", "brownout", "sw", ... */
const char* diagnostics_reset_reason(void);

/**
 * Main control task only, once per pass of its loop: `sample_ms` is the time of the last control
 * step (orgasm_control_get_last_update_ms()). A few instructions; the lock is taken only when a
 * step is new (about 35 times a second).
 */
void diagnostics_control_step(uint32_t sample_ms);

/**
 * The longest gap between two control steps since the first one (or since the last reset), ms,
 * and the millis of the step that ended it (0 if none yet). Any task.
 */
void diagnostics_control_gap(uint32_t* max_gap_ms, uint32_t* max_at_ms);

/** Start measuring the longest gap afresh. Any task. */
void diagnostics_control_gap_reset(void);

#ifdef __cplusplus
}
#endif

#endif
