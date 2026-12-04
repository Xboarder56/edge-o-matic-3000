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

/**
 * @brief The control task, while data_logger_tick does not run (update mode): once the writer of
 *        a stopped recording has ended, show and log how it went ("Recording stopped.").
 */
void data_logger_closing_poll(void);

/**
 * @brief Start a recording. Refused, with a message, while the last one is still being saved
 *        (data_logger_file_open()); never waits for the card. The writer task opens the file in
 *        the background: "Recording started" shows when it has, or "Error opening logfile!" and
 *        the recording ends if it cannot.
 */
void data_logger_start_recording(void);
/**
 * @brief Stop the recording. Returns at once: from here on nothing is recording, and the writer
 *        task saves and closes the file on its own. "Recording stopped." (or the save error)
 *        shows when it has.
 */
void data_logger_stop_recording(void);
/** A recording is running: rows and marks go into it. False from the moment it is stopped. */
bool data_logger_is_recording(void);
/**
 * @brief A recording file is open: one is running, or a stopped one is still being saved. Nobody
 *        else may read or write the card's recordings until this is false. Safe from any task.
 */
bool data_logger_file_open(void);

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

/**
 * @brief Least free stack, in bytes, any recording's writer task has had since power-on, the
 *        card's error paths included (0 before the first writer ran). Updated while the writer
 *        runs, so a writer stuck on the card is counted too. Safe from any task.
 */
uint32_t data_logger_get_writer_stack_min(void);

typedef enum {
    DATA_LOGGER_OK,
    DATA_LOGGER_NO_SD,
    DATA_LOGGER_OPEN_FAILED,
    DATA_LOGGER_SAVE_FAILED,
    // The control task did not get to the request in time (or a firmware update began). The
    // request is withdrawn and never carried out, unless the control task had begun it already.
    DATA_LOGGER_TIMEOUT,
    // A start: refused, the last recording is still being saved.
    DATA_LOGGER_SAVING,
} data_logger_result_t;

typedef struct {
    // A start: the recording now open. A stop: the one it stopped. "" if none, or if `starting`.
    char name[48];
    // A start: the recording runs, but its writer had not opened the file when the wait ended
    // (a slow card). DATA_LOGGER_OK is returned; if the open fails later, the recording ends.
    bool starting;
    // A stop: it stopped a recording; `dropped` is that recording's rows lost.
    bool closed;
    // Stopped, but the writer had not finished saving when the wait ended: the result is not
    // known (`writer_stack_free` 0). DATA_LOGGER_OK is returned.
    bool saving;
    uint32_t dropped;
    // Stopped and saved (or not): least free stack its writer had, in bytes.
    uint32_t writer_stack_free;
} data_logger_reply_t;

/**
 * @brief Start or stop the recording from a task other than the control task (the WebSocket).
 *
 * The control task carries the request out at its next step, quietly (no message on the screen);
 * this waits for it, and then for the writer to open the file (a start) or to save (a stop), all
 * within `timeout_ms` (the writer at most 1 s). A start while a recording is open, or a stop while
 * none is, changes nothing and returns DATA_LOGGER_OK. Never call it on the control task.
 */
data_logger_result_t
data_logger_request(bool start, uint32_t timeout_ms, data_logger_reply_t* reply);
/**
 * @brief File name of the recording that is open, without the folder ("log-20261204-101500.csv").
 *
 * Safe from any task.
 *
 * @return false, and an empty string, if no recording is open or `size` is too small for it.
 */
bool data_logger_get_recording_name(char* out, size_t size);

/**
 * @brief Milliseconds since the running recording started, into `out`. Safe from any task.
 * @return false (and `out` 0) if no recording is running.
 */
bool data_logger_get_recording_elapsed_ms(uint32_t* out);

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
