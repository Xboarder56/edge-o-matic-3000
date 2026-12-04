#ifndef __util__record_request_h
#define __util__record_request_h

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

/**
 * Requests to start or stop the SD-card recording from tasks that do not own the logger (the
 * WebSocket task). The logger has no lock, so only the control task opens and closes recordings:
 * a request is posted here, the control task takes it at its next step and reports the result,
 * and the requester waits for that report. Kept apart from data_logger.c so that it has no device
 * dependencies and is covered by the native tests (test/test_native/test_record_request.c).
 *
 * The caller holds one lock around every call (data_logger.c uses a spinlock).
 *
 * - A request that is not yet taken is replaced by a later one: the last word counts.
 * - Every request gets a number; a report covers every request up to the one taken, so a requester
 *   whose request was replaced gets the result of the one that replaced it.
 * - A requester that stops waiting withdraws its request (record_request_withdraw), so a request
 *   never runs after its requester has given up on it.
 */

typedef enum {
    RECORD_REQUEST_NONE,
    RECORD_REQUEST_START,
    RECORD_REQUEST_STOP,
} record_request_action_t;

typedef enum {
    // Done, or nothing to do (already recording / already stopped).
    RECORD_RESULT_OK,
    // No SD card.
    RECORD_RESULT_NO_SD,
    // The recording file could not be opened (or the logger could not get its memory).
    RECORD_RESULT_OPEN_FAILED,
    // Stopped, but the last rows did not all reach the card.
    RECORD_RESULT_SAVE_FAILED,
    // Not started: the last recording is still being saved and closed.
    RECORD_RESULT_SAVING,
} record_result_t;

typedef struct {
    uint32_t posted;   // number of the last request posted
    uint32_t taken;    // number of the request being carried out, or last carried out
    uint32_t done;     // all requests up to this number are reported
    record_request_action_t action; // waiting to be taken; NONE if none waits
    record_result_t result;         // of request `done`
} record_request_t;

#define RECORD_REQUEST_INIT                                                                        \
    { 0 }

/** Post a request. Returns its number, to wait on with record_request_done(). */
uint32_t record_request_post(record_request_t* rr, record_request_action_t action);

/** The owner: take the waiting request (NONE if none waits). Report it with record_request_report(). */
record_request_action_t record_request_take(record_request_t* rr);

/** The owner: the result of the request taken last. */
void record_request_report(record_request_t* rr, record_result_t result);

/**
 * The requester gives up on request `id`: if it still waits to be taken, it is dropped and never
 * carried out. A request already taken, or replaced by a later one (which belongs to whoever posted
 * that), is left alone.
 * @return true if the request was dropped.
 */
bool record_request_withdraw(record_request_t* rr, uint32_t id);

/** Request `id` has been carried out and reported (or replaced by one that has); `result` is set. */
bool record_request_done(const record_request_t* rr, uint32_t id, record_result_t* result);

#ifdef __cplusplus
}
#endif

#endif
