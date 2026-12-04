#ifndef __data_logger_h
#define __data_logger_h

#ifdef __cplusplus
extern "C" {
#endif

#include "orgasm_control.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Data logger module — handles CSV recording to SD card and classic serial output.
 * Extracted from orgasm_control.c to decouple logging from control logic.
 */

void data_logger_init(void);

/**
 * @brief Called once per orgasm_control tick to write CSV data.
 * @param millis_offset  Milliseconds since recording started (for CSV timestamp column).
 */
void data_logger_tick(unsigned long millis_offset);

void data_logger_start_recording(void);
void data_logger_stop_recording(void);
/** Stop and report whether the final batch reached storage. */
bool data_logger_finish_recording(void);
bool data_logger_is_recording(void);

/**
 * @brief Rows lost because the card fell behind (the writer's ring was full): in the open
 *        recording, or else in the last one closed since power-on. Safe from any task.
 */
uint32_t data_logger_get_dropped(void);

/**
 * @brief Least free stack, in bytes, of the last recording's writer task (0 before the first
 *        recording closes). Safe from any task.
 */
uint32_t data_logger_get_writer_stack_free(void);

typedef enum {
    DATA_LOGGER_OK,
    DATA_LOGGER_NO_SD,
    DATA_LOGGER_OPEN_FAILED,
    DATA_LOGGER_SAVE_FAILED,
    // The control task did not get to the request in time. It is still carried out.
    DATA_LOGGER_TIMEOUT,
} data_logger_result_t;

/**
 * @brief Start or stop the recording from a task other than the control task (the WebSocket).
 *
 * The control task carries the request out at its next step, quietly (no message on the screen);
 * this waits for it, up to `timeout_ms`. A start while a recording is open, or a stop while none
 * is, changes nothing and returns DATA_LOGGER_OK. Never call it on the control task.
 */
data_logger_result_t data_logger_request(bool start, uint32_t timeout_ms);
/**
 * @brief File name of the recording that is open, without the folder ("log-20261204-101500.csv").
 *
 * Safe from any task.
 *
 * @return false, and an empty string, if no recording is open or `size` is too small for it.
 */
bool data_logger_get_recording_name(char* out, size_t size);

/**
 * @brief Write a mark into the open recording: the next row gets "mark<id>" in its events column.
 *
 * Safe from any task. Every call with a valid id is also sent to WebSocket clients that
 * subscribed to events, as a "mark" event.
 *
 * @param id 1 to 9.
 * @return true if a recording is open and took the mark; false otherwise (nothing is written).
 */
bool data_logger_mark(uint8_t id);

#ifdef __cplusplus
}
#endif

#endif
