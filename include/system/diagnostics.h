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

/** The main control task and the plugin task, once created (app_main). */
void diagnostics_set_tasks(void* main_task, void* plugin_task);

/**
 * The least free stack there has been, in bytes, of the main control task (which also runs the
 * HAL and UI ticks) and the plugin task: -1 for a task not created yet. And of the task calling
 * this (the httpd task, for a WebSocket command). uxTaskGetStackHighWaterMark() on ESP-IDF counts
 * in bytes (StackType_t is uint8_t). It scans the task's unused stack for the fill pattern: a few
 * microseconds, no lock.
 */
void diagnostics_stacks(int32_t* main_bytes, int32_t* plugin_bytes, int32_t* current_bytes);

#ifdef __cplusplus
}
#endif

#endif
